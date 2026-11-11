/*
 * Lab6 Part 2 : TIM1 -> ADC1 (internal temperature sensor) -> DMA1 CH1 (circular)
 *
 * Based on the TA's "timer_trigger_adc_DMA_ver" main.c.
 *   [TODO]  = a "to do" left by the TA, now filled in
 *   [FIX]   = a change to the TA's code needed for it to work in this CubeMX/FreeRTOS project
 *   [ADDED] = support code the TA's file relied on but did not contain
 *
 * Flow:
 *   TIM1 update (20 Hz) --TRGO--> ADC1 converts temp sensor --DMA--> sample_buffer[256] (circular)
 *   first  half (0..127)   full -> DMA HT IRQ -> HAL_ADC_ConvHalfCpltCallback -> queue(0) -> task prints top half
 *   second half (128..255) full -> DMA TC IRQ -> HAL_ADC_ConvCpltCallback     -> queue(1) -> task prints bottom half
 *
 * Trigger frequency: f = TIM1CLK / ((PSC+1)(ARR+1)(RCR+1)) = 80 MHz / (4000 * 1000 * 1) = 20 Hz
 *   -> one half (128 samples) every 128 / 20 = 6.4 s
 */
#include "main.h"
#include "cmsis_os.h"   /* [ADDED] CMSIS-RTOS v2 */
#include <stdio.h>      /* [ADDED] printf */


TIM_HandleTypeDef htim1;
ADC_HandleTypeDef hadc1;
DMA_HandleTypeDef hdma1;
UART_HandleTypeDef huart1;   /* [ADDED] UART for printing */


//to do: declare RTOS object to commute between ISR and RTOS task
/* [TODO] message queue: ISR puts which half is ready (0 = top half, 1 = bottom half) */
osMessageQueueId_t printQueueHandle;
osThreadId_t printTaskHandle;
const osThreadAttr_t printTask_attributes = {
    .name = "printTask",
    .stack_size = 512 * 4,
    .priority = (osPriority_t) osPriorityNormal,
};

#define SAMPLE_BUFFER_SIZE  256
#define HALF_BUFFER_SIZE    (SAMPLE_BUFFER_SIZE / 2)
uint16_t sample_buffer[SAMPLE_BUFFER_SIZE];

#define BUFFER_TOP_HALF     0U
#define BUFFER_BOTTOM_HALF  1U

void SystemClock_Config(void);   /* [ADDED] defined below */


void Error_Handler()
{
    __disable_irq();
    while (1)
    {

    }
}


/* [ADDED] printf -> USART1 (ST-LINK virtual COM port) */
int __io_putchar(int ch)
{
    HAL_UART_Transmit(&huart1, (uint8_t *)&ch, 1, HAL_MAX_DELAY);
    return ch;
}


void HAL_ADC_MspInit(ADC_HandleTypeDef* hadc)
{
    if(hadc->Instance == ADC1)
    {
        /* Peripheral clock enable */
        __HAL_RCC_ADC_CLK_ENABLE();
    }

}


void HAL_ADC_MspDeInit(ADC_HandleTypeDef* hadc)
{
    if(hadc->Instance==ADC1)
    {
        /* Peripheral clock disable */
        __HAL_RCC_ADC_CLK_DISABLE();
    }

}

void ADC1_Init(void)
{
    ADC_MultiModeTypeDef multimode = {0};
    ADC_ChannelConfTypeDef sConfig = {0};

  /** Common config
  */
    hadc1.Instance = ADC1;
    hadc1.Init.ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV4;//ADC_CLOCK_ASYNC_DIV1;
    hadc1.Init.Resolution = ADC_RESOLUTION_12B;
    hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    hadc1.Init.ScanConvMode = ADC_SCAN_DISABLE;
    hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    hadc1.Init.LowPowerAutoWait = DISABLE;
    hadc1.Init.ContinuousConvMode = DISABLE;
    hadc1.Init.NbrOfConversion = 1;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConv = ADC_EXTERNALTRIG_T1_TRGO;
    hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_RISING;
    hadc1.Init.DMAContinuousRequests = DISABLE;
    hadc1.Init.Overrun = ADC_OVR_DATA_PRESERVED;
    hadc1.Init.OversamplingMode = DISABLE;
    if (HAL_ADC_Init(&hadc1) != HAL_OK)
    {
        Error_Handler();
    }

    if (HAL_ADCEx_Calibration_Start(&hadc1, ADC_SINGLE_ENDED) != HAL_OK)
    {
        Error_Handler();
    }

  /** Configure the ADC multi-mode
  */
    multimode.Mode = ADC_MODE_INDEPENDENT;
    if (HAL_ADCEx_MultiModeConfigChannel(&hadc1, &multimode) != HAL_OK)
    {
        Error_Handler();
    }

  /** Configure Regular Channel
  */
    sConfig.Channel = ADC_CHANNEL_TEMPSENSOR;
    sConfig.Rank = ADC_REGULAR_RANK_1;
    /* [FIX] 2.5 cycles @ 20 MHz = 125 ns, but the temp sensor needs >= 5 us sampling time (datasheet t_S_temp).
     *       247.5 cycles @ 20 MHz = 12.4 us  -> OK. */
    sConfig.SamplingTime = ADC_SAMPLETIME_247CYCLES_5;//ADC_SAMPLETIME_2CYCLES_5;
    sConfig.SingleDiff = ADC_SINGLE_ENDED;
    sConfig.OffsetNumber = ADC_OFFSET_NONE;
    sConfig.Offset = 0;
    if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
    {
        Error_Handler();
    }

}



/* DMA transfer complete (TC): second half sample_buffer[128..255] is full */
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *hadc)
{
	//to do: inform RTOS task to print out sensor data
    /* [TODO] */
    if (hadc->Instance == ADC1)
    {
        uint8_t half = BUFFER_BOTTOM_HALF;
        osMessageQueuePut(printQueueHandle, &half, 0U, 0U);   /* timeout must be 0 in ISR */
    }
}

/* DMA half transfer (HT): first half sample_buffer[0..127] is full */
void HAL_ADC_ConvHalfCpltCallback(ADC_HandleTypeDef *hadc)
{
    	//to do: inform RTOS task to print out sensor data
    /* [TODO] */
    if (hadc->Instance == ADC1)
    {
        uint8_t half = BUFFER_TOP_HALF;
        osMessageQueuePut(printQueueHandle, &half, 0U, 0U);
    }
}

void DMA1_Channel1_IRQHandler(void)
{
    /* HAL_ADC_Start_DMA() with DMAContinuousRequests = DISABLE puts the ADC in DMA one-shot mode
     * (DMACFG = 0): it would stop issuing DMA requests after the first 256 samples.
     * Setting ADC_CFGR_DMACFG directly at register level (LL style) switches it to DMA circular mode,
     * so the circular DMA keeps refilling sample_buffer forever. */
    SET_BIT(hadc1.Instance->CFGR, ADC_CFGR_DMACFG);
    HAL_DMA_IRQHandler(&hdma1);
}

void ADC1_DMA1CH1_init()
{
    __HAL_RCC_DMA1_CLK_ENABLE();

    hdma1.Instance = DMA1_Channel1;
    hdma1.Init.Request = DMA_REQUEST_0;   /* [FIX] DMA1 CH1 request 0 = ADC1 (CSELR), set explicitly */
    hdma1.Init.Direction = DMA_PERIPH_TO_MEMORY;
    hdma1.Init.PeriphInc = DMA_PINC_DISABLE;
    hdma1.Init.MemInc = DMA_MINC_ENABLE;
    hdma1.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    hdma1.Init.MemDataAlignment = DMA_MDATAALIGN_HALFWORD;
    hdma1.Init.Mode = DMA_CIRCULAR;
    hdma1.Init.Priority = DMA_PRIORITY_HIGH;

    if (HAL_DMA_Init(&hdma1) != HAL_OK)
    {
        Error_Handler();
    }

    __HAL_LINKDMA(&hadc1, DMA_Handle, hdma1);

    ADC1_Init();

    /* [FIX] NVIC_SetVector() is an Mbed-OS idiom (vector table in RAM). Here the vector table is in flash
     *       and the startup file already points DMA1_Channel1 to DMA1_Channel1_IRQHandler(), so it is not needed
     *       (writing to the flash vector table would fault). */
    // NVIC_SetVector(DMA1_Channel1_IRQn, (uint32_t)&DMA1_Channel1_IRQHandler);

    /* [FIX] priority 0 -> 5: the callbacks call FreeRTOS API (osMessageQueuePut), which is only allowed
     *       from IRQs with priority >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5). */
    HAL_NVIC_SetPriority(DMA1_Channel1_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
}



void HAL_TIM_Base_MspInit(TIM_HandleTypeDef* htim_base)
{
    if(htim_base->Instance == TIM1)
    {
        __HAL_RCC_TIM1_CLK_ENABLE();
    }
}

void HAL_TIM_Base_MspDeInit(TIM_HandleTypeDef* htim_base)
{
    if(htim_base->Instance == TIM1)
    {
        __HAL_RCC_TIM1_CLK_DISABLE();
    }
}


static void TIM1_Init(void)
{
    TIM_ClockConfigTypeDef sClockSourceConfig = {0};
    TIM_MasterConfigTypeDef sMasterConfig = {0};

    /* f_trigger = 80 MHz / ((3999+1) * (999+1)) = 20 Hz */
    htim1.Instance = TIM1;
    htim1.Init.Prescaler = 4000 - 1;
    htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
    htim1.Init.Period = 1000 - 1;
    htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
    htim1.Init.RepetitionCounter = 0;   /* [ADDED] explicit: update event on every overflow */
    htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    if (HAL_TIM_Base_Init(&htim1) != HAL_OK)
    {
        Error_Handler();
    }
    sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
    if (HAL_TIM_ConfigClockSource(&htim1, &sClockSourceConfig) != HAL_OK)
    {
        Error_Handler();
    }
    sMasterConfig.MasterOutputTrigger = TIM_TRGO_UPDATE;
    sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
    if (HAL_TIMEx_MasterConfigSynchronization(&htim1, &sMasterConfig) != HAL_OK)
    {
        Error_Handler();
    }
}


/* [ADDED] USART1 = ST-LINK virtual COM port (PB6/PB7, pins set up in HAL_UART_MspInit) */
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


/* [ADDED] raw ADC value -> temperature * 100 (uses factory calibration TS_CAL1 @ 30 C, TS_CAL2 @ 130 C) */
static int32_t raw_to_centi_celsius(uint32_t raw)
{
    const int32_t VDDA_MV = 3300;
    const int32_t cal1 = *TEMPSENSOR_CAL1_ADDR;
    const int32_t cal2 = *TEMPSENSOR_CAL2_ADDR;
    int32_t adj = (int32_t)raw * VDDA_MV / TEMPSENSOR_CAL_VREFANALOG;
    return (adj - cal1) * (TEMPSENSOR_CAL2_TEMP - TEMPSENSOR_CAL1_TEMP) * 100 / (cal2 - cal1)
           + TEMPSENSOR_CAL1_TEMP * 100;
}


//to do: define the RTOS task function to recieve the printing events
/* [TODO] waits for "half ready" events from the DMA ISR and prints that half of sample_buffer */
void PrintTask(void *argument)
{
    uint8_t half;
    uint32_t round = 0;

    for (;;)
    {
        if (osMessageQueueGet(printQueueHandle, &half, NULL, osWaitForever) != osOK)
        {
            continue;
        }

        uint32_t start = (half == BUFFER_TOP_HALF) ? 0U : HALF_BUFFER_SIZE;
        const uint16_t *p = &sample_buffer[start];
        uint32_t sum = 0;

        printf("\r\n[%lu] %s half: sample_buffer[%lu..%lu]  tick=%lu ms\r\n",
               (unsigned long)round++,
               (half == BUFFER_TOP_HALF) ? "TOP" : "BOTTOM",
               (unsigned long)start, (unsigned long)(start + HALF_BUFFER_SIZE - 1),
               (unsigned long)osKernelGetTickCount());

        for (uint32_t i = 0; i < HALF_BUFFER_SIZE; i++)
        {
            sum += p[i];
            printf("%4u%s", p[i], ((i % 16U) == 15U) ? "\r\n" : " ");
        }

        int32_t t100 = raw_to_centi_celsius(sum / HALF_BUFFER_SIZE);
        printf("avg raw=%lu  avg T=%ld.%02ld C\r\n",
               (unsigned long)(sum / HALF_BUFFER_SIZE), (long)(t100 / 100), (long)(t100 % 100));
    }
}

int main()
{
    HAL_Init();
    SystemClock_Config();

    //to do: init UART for printing function
    UART1_Init();   /* [TODO] */
    printf("\r\n=== lab6 part2: TIM1(20 Hz) -> ADC1 temp sensor -> DMA circular, buffer %d ===\r\n",
           SAMPLE_BUFFER_SIZE);

    TIM1_Init();
    ADC1_DMA1CH1_init();

    //to do: init some RTOS object and task
    /* [TODO] */
    osKernelInitialize();
    printQueueHandle = osMessageQueueNew(4, sizeof(uint8_t), NULL);
    printTaskHandle  = osThreadNew(PrintTask, NULL, &printTask_attributes);
    if (printQueueHandle == NULL || printTaskHandle == NULL)
    {
        Error_Handler();
    }

    /* [TODO] ADC1 -> DMA -> sample_buffer, 256 half-words; HT and TC interrupts are enabled by HAL */
    HAL_ADC_Start_DMA(&hadc1, (uint32_t *)sample_buffer, SAMPLE_BUFFER_SIZE);
    HAL_TIM_Base_Start_IT(&htim1);

    //to do: start RTOS sheduling
    osKernelStart();   /* [TODO] never returns */

    return 0;
}


/* ---------------------------------------------------------------------------------------------- */
/* [ADDED] support code generated by CubeMX for this board (same as Part 1)                      */
/* ---------------------------------------------------------------------------------------------- */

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
