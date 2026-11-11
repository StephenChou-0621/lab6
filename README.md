# lab6

Data acquisition on B-L475E-IOT01A (STM32L475VG) with CMSIS-RTOS v2 (FreeRTOS).

| Folder | Task |
|---|---|
| `lab6_adc/` | Part 1: TIM1 (1 Hz) triggers ADC1 on the internal temperature sensor; EOC interrupt notifies an RTOS task through a queue, task prints over USART1 |
| `lab6_dma/` | Part 2: TA's `timer_trigger_adc_DMA_ver` code completed: TIM1 (20 Hz) -> ADC1 -> DMA circular, half/full buffer callbacks -> RTOS task prints each half |
| `lab6_mic/` | Optional: MP34DT01 mic -> DFSDM1 -> DMA circular (16 kHz); top/bottom half events toggle PD14 (D2) / PB0 (D3) for the logic analyzer |
| `main.c` | Original TA skeleton for Part 2 |
| `demo.txt` | Demo steps |
| `La.alc` | Logic analyzer capture (ZEROPLUS LAP-C) |
