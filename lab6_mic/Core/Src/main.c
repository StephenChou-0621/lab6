/*
 * Lab6 Optional : on-board MEMS microphone (MP34DT01) -> DFSDM1 -> DMA circular -> PCM_Buffer
 *                 running continuously under CMSIS-RTOS v2 (FreeRTOS)
 *
 * Microphone wiring on B-L475E-IOT01A:
 *   PE9 = DFSDM1_CKOUT  (clock to microphone)
 *   PE7 = DFSDM1_DATIN2 (PDM data from microphone)
 *
 * Flow:
 *   DFSDM1 channel 2 (PDM in) -> filter 0 (SINC3) -> DMA1 CH4 (circular) -> PCM_Buffer[4096]
 *     first  half (0..2047)    full -> DMA HT -> HAL_DFSDM_FilterRegConvHalfCpltCallback -> toggle pin1 (PD14 / D2)
 *     second half (2048..4095) full -> DMA TC -> HAL_DFSDM_FilterRegConvCpltCallback     -> toggle pin2 (PB0  / D3)
 *
 * Sampling frequency:
 *   DFSDM clock = PCLK2 = 80 MHz
 *   mic clock   = 80 MHz / 40 (output clock divider)          = 2 MHz
 *   fs          = mic clock / (FOSR * IOSR) = 2 MHz / (125*1) = 16 kHz
 *   half buffer = 2048 samples -> a callback (HT or TC) every 2048 / 16000 = 128 ms
 *   pin1 toggles once per buffer round (every 4096 / 16000 = 256 ms) -> square wave, period 512 ms
 *   pin2 toggles once per buffer round as well, its edges are 128 ms after pin1's edges
 *   On the logic analyzer:
 *      fs = PCM_BUFFER_LEN / (time between two consecutive pin1 edges)
 *         = PCM_HALF_LEN   / (time from a pin1 edge to the next pin2 edge)
 */
#include "main.h"
#include "cmsis_os.h"
#include <stdio.h>


/* ----------------------------- configuration ----------------------------- */
#define MIC_CLOCK_DIVIDER   40U      /* 80 MHz / 40 = 2 MHz microphone clock */
#define FILTER_FOSR         125U     /* SINC3 oversampling ratio             */
#define FILTER_IOSR         1U       /* integrator oversampling ratio        */
#define PCM_BUFFER_LEN      4096U
#define PCM_HALF_LEN        (PCM_BUFFER_LEN / 2U)

#define PIN1_PORT           GPIOD    /* Arduino D2 */
#define PIN1_PIN            GPIO_PIN_14
#define PIN2_PORT           GPIOB    /* Arduino D3 */
#define PIN2_PIN            GPIO_PIN_0


/* ----------------------------- handles / data ---------------------------- */
DFSDM_Channel_HandleTypeDef hdfsdm1_channel2;
DFSDM_Filter_HandleTypeDef  hdfsdm1_filter0;
DMA_HandleTypeDef           hdma_dfsdm1_flt0;
UART_HandleTypeDef          huart1;

int32_t PCM_Buffer[PCM_BUFFER_LEN];         /* 24-bit signed PCM samples (in bits 31..8) */

volatile uint32_t half_count = 0;           /* number of top-half events    */
volatile uint32_t full_count = 0;           /* number of bottom-half events */

osThreadId_t statusTaskHandle;
const osThreadAttr_t statusTask_attributes = {
    .name = "statusTask",
    .stack_size = 512 * 4,
    .priority = (osPriority_t) osPriorityNormal,
};

void SystemClock_Config(void);


void Error_Handler(void)
{
    __disable_irq();
    while (1)
    {
    }
}

int __io_putchar(int ch)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)&ch, 1, HAL_MAX_DELAY);
    return ch;
}


/* ----------------------------- callbacks (ISR context) ------------------- */

/* DMA half transfer: PCM_Buffer[0 .. 2047] is filled */
void HAL_DFSDM_FilterRegConvHalfCpltCallback(DFSDM_Filter_HandleTypeDef *hdfsdm_filter)
{
    if (hdfsdm_filter->Instance == DFSDM1_Filter0)
    {
        HAL_GPIO_TogglePin(PIN1_PORT, PIN1_PIN);
        half_count++;
    }
}

/* DMA transfer complete: PCM_Buffer[2048 .. 4095] is filled (DMA wraps to index 0) */
void HAL_DFSDM_FilterRegConvCpltCallback(DFSDM_Filter_HandleTypeDef *hdfsdm_filter)
{
    if (hdfsdm_filter->Instance == DFSDM1_Filter0)
    {
        HAL_GPIO_TogglePin(PIN2_PORT, PIN2_PIN);
        full_count++;
    }
}

void DMA1_Channel4_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_dfsdm1_flt0);
}


/* ----------------------------- MSP: DFSDM filter DMA --------------------- */
/* (channel MSP - clock + PE7/PE9 pins - is in stm32l4xx_hal_msp.c) */
void HAL_DFSDM_FilterMspInit(DFSDM_Filter_HandleTypeDef *hdfsdm_filter)
{
    if (hdfsdm_filter->Instance == DFSDM1_Filter0)
    {
        __HAL_RCC_DMA1_CLK_ENABLE();

        hdma_dfsdm1_flt0.Instance = DMA1_Channel4;              /* DFSDM1_FLT0 = DMA1 channel 4, request 0 */
        hdma_dfsdm1_flt0.Init.Request = DMA_REQUEST_0;
        hdma_dfsdm1_flt0.Init.Direction = DMA_PERIPH_TO_MEMORY;
        hdma_dfsdm1_flt0.Init.PeriphInc = DMA_PINC_DISABLE;
        hdma_dfsdm1_flt0.Init.MemInc = DMA_MINC_ENABLE;
        hdma_dfsdm1_flt0.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
        hdma_dfsdm1_flt0.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
        hdma_dfsdm1_flt0.Init.Mode = DMA_CIRCULAR;              /* run forever, HT + TC interrupts */
        hdma_dfsdm1_flt0.Init.Priority = DMA_PRIORITY_HIGH;
        if (HAL_DMA_Init(&hdma_dfsdm1_flt0) != HAL_OK)
        {
            Error_Handler();
        }
        __HAL_LINKDMA(hdfsdm_filter, hdmaReg, hdma_dfsdm1_flt0);

        HAL_NVIC_SetPriority(DMA1_Channel4_IRQn, 5, 0);
        HAL_NVIC_EnableIRQ(DMA1_Channel4_IRQn);
    }
}


/* ----------------------------- peripheral init --------------------------- */
static void GPIO_Init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();

    HAL_GPIO_WritePin(PIN1_PORT, PIN1_PIN, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(PIN2_PORT, PIN2_PIN, GPIO_PIN_RESET);

    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;

    g.Pin = PIN1_PIN;
    HAL_GPIO_Init(PIN1_PORT, &g);
    g.Pin = PIN2_PIN;
    HAL_GPIO_Init(PIN2_PORT, &g);
}

static void UART1_Init(void)
{
    huart1.Instance = USART1;
    huart1.Init.BaudRate = 115200;
    huart1.Init.WordLength = UART_WORDLENGTH_8B;
    huart1.Init.StopBits = UART_STOPBITS_1;
    huart1.Init.Parity = UART_PARITY_NONE;
    huart1.Init.Mode = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    huart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
    huart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
    if (HAL_UART_Init(&huart1) != HAL_OK)
    {
        Error_Handler();
    }
}

static void DFSDM1_Init(void)
{
    /* channel 2: PDM microphone on DATIN2 (PE7), clock out on CKOUT (PE9) */
    hdfsdm1_channel2.Instance = DFSDM1_Channel2;
    hdfsdm1_channel2.Init.OutputClock.Activation = ENABLE;
    hdfsdm1_channel2.Init.OutputClock.Selection = DFSDM_CHANNEL_OUTPUT_CLOCK_SYSTEM;
    hdfsdm1_channel2.Init.OutputClock.Divider = MIC_CLOCK_DIVIDER;
    hdfsdm1_channel2.Init.Input.Multiplexer = DFSDM_CHANNEL_EXTERNAL_INPUTS;
    hdfsdm1_channel2.Init.Input.DataPacking = DFSDM_CHANNEL_STANDARD_MODE;
    hdfsdm1_channel2.Init.Input.Pins = DFSDM_CHANNEL_SAME_CHANNEL_PINS;
    hdfsdm1_channel2.Init.SerialInterface.Type = DFSDM_CHANNEL_SPI_RISING;
    hdfsdm1_channel2.Init.SerialInterface.SpiClock = DFSDM_CHANNEL_SPI_CLOCK_INTERNAL;
    hdfsdm1_channel2.Init.Awd.FilterOrder = DFSDM_CHANNEL_FASTSINC_ORDER;
    hdfsdm1_channel2.Init.Awd.Oversampling = 1;
    hdfsdm1_channel2.Init.Offset = 0;
    hdfsdm1_channel2.Init.RightBitShift = 0x02;
    if (HAL_DFSDM_ChannelInit(&hdfsdm1_channel2) != HAL_OK)
    {
        Error_Handler();
    }

    /* filter 0: SINC3, FOSR 125, continuous regular conversion, results moved by DMA */
    hdfsdm1_filter0.Instance = DFSDM1_Filter0;
    hdfsdm1_filter0.Init.RegularParam.Trigger = DFSDM_FILTER_SW_TRIGGER;
    hdfsdm1_filter0.Init.RegularParam.FastMode = ENABLE;
    hdfsdm1_filter0.Init.RegularParam.DmaMode = ENABLE;
    hdfsdm1_filter0.Init.InjectedParam.Trigger = DFSDM_FILTER_SW_TRIGGER;
    hdfsdm1_filter0.Init.InjectedParam.ScanMode = DISABLE;
    hdfsdm1_filter0.Init.InjectedParam.DmaMode = DISABLE;
    hdfsdm1_filter0.Init.InjectedParam.ExtTrigger = DFSDM_FILTER_EXT_TRIG_TIM1_TRGO;
    hdfsdm1_filter0.Init.InjectedParam.ExtTriggerEdge = DFSDM_FILTER_EXT_TRIG_RISING_EDGE;
    hdfsdm1_filter0.Init.FilterParam.SincOrder = DFSDM_FILTER_SINC3_ORDER;
    hdfsdm1_filter0.Init.FilterParam.Oversampling = FILTER_FOSR;
    hdfsdm1_filter0.Init.FilterParam.IntOversampling = FILTER_IOSR;
    if (HAL_DFSDM_FilterInit(&hdfsdm1_filter0) != HAL_OK)       /* also calls HAL_DFSDM_FilterMspInit (DMA) */
    {
        Error_Handler();
    }

    if (HAL_DFSDM_FilterConfigRegChannel(&hdfsdm1_filter0, DFSDM_CHANNEL_2, DFSDM_CONTINUOUS_CONV_ON) != HAL_OK)
    {
        Error_Handler();
    }
}


/* ----------------------------- RTOS task -------------------------------- */
/* Not required by the assignment: prints the event counters once per second so the
 * sampling rate can also be checked on the serial monitor (the logic analyzer is the real measurement). */
void StatusTask(void *argument)
{
    uint32_t t0 = osKernelGetTickCount();

    for (;;)
    {
        osDelay(1000);

        uint32_t h = half_count;
        uint32_t f = full_count;
        uint32_t elapsed = osKernelGetTickCount() - t0;
        uint32_t fs = (uint32_t)((uint64_t)(h + f) * PCM_HALF_LEN * 1000U / elapsed);

        printf("t=%5lu ms  top-half events=%4lu  bottom-half events=%4lu  -> fs ~ %lu Hz  (PCM_Buffer[0]=%ld)\r\n",
               (unsigned long)elapsed, (unsigned long)h, (unsigned long)f,
               (unsigned long)fs, (long)(PCM_Buffer[0] >> 8));
    }
}


int main(void)
{
    HAL_Init();
    SystemClock_Config();

    GPIO_Init();
    UART1_Init();
    printf("\r\n=== lab6 optional: MP34DT01 -> DFSDM1 -> DMA circular, PCM_Buffer %u ===\r\n",
           (unsigned)PCM_BUFFER_LEN);
    printf("mic clk = 80 MHz / %u = %lu Hz, fs = mic clk / (%u*%u) = %lu Hz, half buffer every %lu ms\r\n",
           (unsigned)MIC_CLOCK_DIVIDER, (unsigned long)(80000000UL / MIC_CLOCK_DIVIDER),
           (unsigned)FILTER_FOSR, (unsigned)FILTER_IOSR,
           (unsigned long)(80000000UL / MIC_CLOCK_DIVIDER / (FILTER_FOSR * FILTER_IOSR)),
           (unsigned long)(PCM_HALF_LEN * 1000UL / (80000000UL / MIC_CLOCK_DIVIDER / (FILTER_FOSR * FILTER_IOSR))));
    printf("pin1 = PD14 (D2) toggles on top-half, pin2 = PB0 (D3) toggles on bottom-half\r\n");

    DFSDM1_Init();

    osKernelInitialize();
    statusTaskHandle = osThreadNew(StatusTask, NULL, &statusTask_attributes);
    if (statusTaskHandle == NULL)
    {
        Error_Handler();
    }

    /* start continuous recording: DMA keeps refilling PCM_Buffer (circular) */
    if (HAL_DFSDM_FilterRegularStart_DMA(&hdfsdm1_filter0, PCM_Buffer, PCM_BUFFER_LEN) != HAL_OK)
    {
        Error_Handler();
    }

    osKernelStart();   /* never returns */

    while (1)
    {
    }
}


/* ----------------------------- CubeMX support code ----------------------- */

/* System clock: MSI 4 MHz -> PLL (M=1, N=40, R=2) -> SYSCLK = HCLK = PCLK1 = PCLK2 = 80 MHz */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
    {
        Error_Handler();
    }

    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_LSE | RCC_OSCILLATORTYPE_MSI;
    RCC_OscInitStruct.LSEState = RCC_LSE_ON;
    RCC_OscInitStruct.MSIState = RCC_MSI_ON;
    RCC_OscInitStruct.MSICalibrationValue = 0;
    RCC_OscInitStruct.MSIClockRange = RCC_MSIRANGE_6;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_MSI;
    RCC_OscInitStruct.PLL.PLLM = 1;
    RCC_OscInitStruct.PLL.PLLN = 40;
    RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
    RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
    RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
    {
        Error_Handler();
    }

    HAL_RCCEx_EnableMSIPLLMode();
}

/* HAL time base is TIM6 (SysTick is used by FreeRTOS) */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6)
    {
        HAL_IncTick();
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;
}
#endif
