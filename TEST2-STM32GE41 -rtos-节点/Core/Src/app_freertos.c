/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : app_freertos.c
  * Description        : Code for freertos applications
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"
#include "cmsis_os.h"
#include "task.h"
#include "semphr.h"
#include "queue.h"
/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "OLED.h"
#include "sensor.h"
#include "lora.h"
#include <stdio.h>

#define INIT_TASK_STACK_WORDS        512U
#define LORA_SEND_TASK_STACK_WORDS   512U
#define LORA_RX_TASK_STACK_WORDS     512U
#define SENSOR_TASK_STACK_WORDS      768U
#define OLED_TASK_STACK_WORDS        256U

TaskHandle_t InitTaskHandle;
SemaphoreHandle_t xBinarySemaphore2;
uint8_t init_flag=0;
volatile uint32_t g_rtos_fault_reason = 0;
volatile uint32_t g_rtos_fault_free_heap = 0;
volatile uint32_t g_rtos_fault_min_ever_free_heap = 0;
volatile const char *g_rtos_fault_task_name = NULL;
volatile UBaseType_t g_init_stack_watermark = 0;
volatile UBaseType_t g_lora_send_stack_watermark = 0;
volatile UBaseType_t g_lora_rx_stack_watermark = 0;
volatile UBaseType_t g_sensor_stack_watermark = 0;

static StaticSemaphore_t xBinarySemaphore2Buffer;
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN Variables */

/* USER CODE END Variables */
/* Definitions for defaultTask */


/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */

/* USER CODE END FunctionPrototypes */

void init_task(void *argument);
void lora_send_task(void *argument);
void lora_rx_task(void *argument);
void sensor_task(void *argument);
void oled_display_task(void *argument);

void MX_FREERTOS_Init(void); /* (MISRA C 2004 rule 8.1) */

/**
  * @brief  FreeRTOS initialization
  * @param  None
  * @retval None
  */
void MX_FREERTOS_Init(void) {
  /* USER CODE BEGIN Init */
  /*
   * 先创建任务间同步对象，再启动各个任务。
   * 这样可以避免任务刚运行时访问到空的信号量句柄。
   */
  xBinarySemaphore2 = xSemaphoreCreateBinaryStatic(&xBinarySemaphore2Buffer);
  
  /* 检查信号量是否创建成功。 */
  if (xBinarySemaphore2 == NULL) {
      // 内存不足或句柄创建失败时，可在这里进入错误指示。
      // 例如点亮故障 LED 后停机，便于现场排查。
      // HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_SET);
      // while(1);
  }

  /* 初始状态无信号，等待采样任务主动释放。 */
  
  BaseType_t r;
  /* InitTask */
  r = xTaskCreate(init_task,
                  "init_task",
                  INIT_TASK_STACK_WORDS,
                  NULL,
                  4,
                  &InitTaskHandle);

  BaseType_t rSensor, rOled, rLoraRx;
  /* LoRa sends synchronously from lora_rx_task after a poll frame. */
  /* LoraRx 任务栈设为 512，给数据拷贝和 HAL 调用留出余量。 */
  rLoraRx = xTaskCreate(lora_rx_task,
                        "lora_rx_task",
                        LORA_RX_TASK_STACK_WORDS,
                        NULL,
                        2,
                        NULL);
  rSensor = xTaskCreate(sensor_task,
                        "sensor_task",
                        SENSOR_TASK_STACK_WORDS,
                        NULL,
                        3,
                        NULL);
  rOled   = xTaskCreate(oled_display_task,
                        "oled_display_task",
                        OLED_TASK_STACK_WORDS,
                        NULL,
                        2,
                        NULL);

  configASSERT(r == pdPASS);
  configASSERT(rLoraRx == pdPASS);
  configASSERT(rSensor == pdPASS);
  configASSERT(rOled == pdPASS);
  
  /* USER CODE END Init */

  /* USER CODE BEGIN RTOS_MUTEX */
  // 同步对象已在 Init 段提前创建。
  /* USER CODE END RTOS_MUTEX */

  /* USER CODE BEGIN RTOS_SEMAPHORES */
  // 同步对象已在 Init 段提前创建。
  /* USER CODE END RTOS_SEMAPHORES */
  sensorThresholds.temp_threshold = 40.0f; // default
  sensorThresholds.pH_threshold = 10.0f;    // default
  sensorThresholds.tds_threshold = 500.0f; // default
  sensorThresholds.TU_threshold = 800.0f;  // default
  /* USER CODE BEGIN RTOS_TIMERS */
  /* start timers, add new ones, ... */
  /* USER CODE END RTOS_TIMERS */

  /* USER CODE BEGIN RTOS_QUEUES */
  /* add queues, ... */
  /* USER CODE END RTOS_QUEUES */

  /* Create the thread(s) */
  /* creation of defaultTask */


  /* USER CODE BEGIN RTOS_THREADS */
  /* add threads, ... */
  /* USER CODE END RTOS_THREADS */

  /* USER CODE BEGIN RTOS_EVENTS */
  /* add events, ... */
  /* USER CODE END RTOS_EVENTS */

}

/* USER CODE BEGIN Header_init_task */
/**
  * @brief  Function implementing the init_task thread.
  * @param  argument: Not used
  * @retval None
  */
/* USER CODE END Header_init_task */
void init_task(void *argument)
{
  /* USER CODE BEGIN init_task */
  /* Init peripherals once */
  OLED_Init();
  OLED_ShowString(16,0,"temp:",OLED_8X16);
  OLED_ShowString(16,16,"ph:",OLED_8X16);
  OLED_ShowString(16,32,"tds:",OLED_8X16);
  OLED_ShowString(16,48,"TUR:",OLED_8X16);
  OLED_Update();
  LoraUart1RxPause();
  sensor_init();

  /* Infinite loop */
  for(;;)
  {
    g_init_stack_watermark = uxTaskGetStackHighWaterMark(NULL);
    init_flag=lora_init();

    /* LoRa init succeeds once; keep the task suspended instead of deleting it.
       This avoids the idle task reclaim path that was asserting in prvDeleteTCB. */
    if(init_flag==1)
    {
      vTaskSuspend(NULL);
    }
  
    /* Retry delay if init failed - avoid tight loops */
    vTaskDelay(pdMS_TO_TICKS(1000));

  }
  /* USER CODE END StartDefaultTask */
}

/* Private application code --------------------------------------------------*/
/* USER CODE BEGIN Application */
void lora_send_task(void *argument)
{
  /* USER CODE BEGIN lora_send_task */
  /* Infinite loop */
  for(;;)
  {
    g_lora_send_stack_watermark = uxTaskGetStackHighWaterMark(NULL);
    /* 每轮等待一次信号量，收到网关轮询后再采样并回传。 */
    if (g_lora_send_pending != 0U)
    {
      uint8_t should_send = 0U;

      taskENTER_CRITICAL();
      if (g_lora_send_pending != 0U)
      {
        g_lora_send_pending--;
        should_send = 1U;
      }
      taskEXIT_CRITICAL();

      if((should_send != 0U) && (init_flag==1))
      {
        lora_send_data();
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));


  }
}

void lora_rx_task(void *argument)
{
  /* Keep LoRa on a polling path: no USART1 RX interrupt/DMA while RTOS runs. */
  while(init_flag == 0U)
  {
    vTaskDelay(pdMS_TO_TICKS(20));
  }

  LoraUart1RxPause();

  for(;;)
  {
    g_lora_rx_stack_watermark = uxTaskGetStackHighWaterMark(NULL);
    lora_poll_receive_once(5U);
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}
void sensor_task(void *argument)
{
  /* USER CODE BEGIN sensor_task */
  /* Infinite loop */
  for(;;)
  {
    g_sensor_stack_watermark = uxTaskGetStackHighWaterMark(NULL);
    temp_read();
    tds_value();
    ph_value();
    TU_Value_Conversion();
    // printf("ADC CH1=%u, CH2=%u, CH3=%u\r\n", adc_value[0], adc_value[1], adc_value[2]);
    if(sensorData.temp > sensorThresholds.temp_threshold ||
       sensorData.pH_Value > sensorThresholds.pH_threshold ||
       sensorData.tds_Value > sensorThresholds.tds_threshold ||
       sensorData.TU_Value > sensorThresholds.TU_threshold)
    {
      HAL_GPIO_WritePin(gpio_buzzer_GPIO_Port,gpio_buzzer_Pin,GPIO_PIN_RESET);
    }
    else
    {
      HAL_GPIO_WritePin(gpio_buzzer_GPIO_Port,gpio_buzzer_Pin,GPIO_PIN_SET);
    }
    /* xSemaphoreGive(xBinarySemaphore1); // 发送信号量，已改为由串口接收流程触发。 */
    xSemaphoreGive(xBinarySemaphore2); // 通知 OLED 刷新显示
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}
void oled_display_task(void *argument)
{
  /* USER CODE BEGIN oled_display_task */
  /* Infinite loop */
  for(;;)
  {
    if (xSemaphoreTake(xBinarySemaphore2, portMAX_DELAY) == pdTRUE)// 等待传感器采样完成
    {
OLED_ShowFloatNum(72,0,sensorData.temp,2,1,OLED_8X16);
OLED_ShowFloatNum(72,16,sensorData.pH_Value,2,1,OLED_8X16);
OLED_ShowFloatNum(72,32,sensorData.tds_Value,4,1,OLED_8X16);
OLED_ShowFloatNum(72,48,sensorData.TU_Value,4,1,OLED_8X16);
OLED_Update();
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
/* USER CODE END Application */
/* Diagnostic hooks for FreeRTOS (stack overflow / malloc failure) */
#if (configCHECK_FOR_STACK_OVERFLOW > 0)
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
  (void)xTask;
  g_rtos_fault_reason = 1U;
  g_rtos_fault_task_name = pcTaskName;
  g_rtos_fault_free_heap = xPortGetFreeHeapSize();
  g_rtos_fault_min_ever_free_heap = xPortGetMinimumEverFreeHeapSize();
  taskDISABLE_INTERRUPTS();
  if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0U)
  {
    __BKPT(1);
  }
  for(;;){}
}
#endif

#if (configUSE_MALLOC_FAILED_HOOK == 1)
void vApplicationMallocFailedHook(void)
{
  g_rtos_fault_reason = 2U;
  g_rtos_fault_task_name = NULL;
  g_rtos_fault_free_heap = xPortGetFreeHeapSize();
  g_rtos_fault_min_ever_free_heap = xPortGetMinimumEverFreeHeapSize();
  taskDISABLE_INTERRUPTS();
  if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0U)
  {
    __BKPT(2);
  }
  for(;;){}
}
#endif

