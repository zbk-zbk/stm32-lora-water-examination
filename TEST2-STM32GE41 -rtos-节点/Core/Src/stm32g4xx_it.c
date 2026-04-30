/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    stm32g4xx_it.c
  * @brief   Interrupt Service Routines.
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
#include "main.h"
#include "stm32g4xx_it.h"
/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "FreeRTOS.h"
#include "semphr.h"
#include <stdio.h>
#include <string.h> /* memcpy */
#include "lora.h"   /* 访问 SensorThresholds 和 sensorThresholds */
extern UART_HandleTypeDef huart1;
extern UART_HandleTypeDef huart2;
extern DMA_HandleTypeDef hdma_usart1_rx;

/* USART1/LoRa 调试计数：用于在线观察收发次数、错误类型和丢帧情况。 */
volatile uint32_t g_uart1_tx_isr_count = 0; /* USART1 发送完成中断次数 */
/* UART 错误统计：记录最近一次硬件错误，便于调试 LoRa 串口链路。 */
volatile uint32_t g_uart1_error_count = 0;
volatile uint32_t g_uart1_last_error = 0;
volatile uint32_t g_lora_rx_event_count = 0;      /* 收到完整帧或丢弃帧的事件计数 */
volatile uint32_t g_lora_rx_last_event_type = 0; /* 1=有效帧，2=无效/丢弃帧 */
volatile uint32_t g_lora_rx_drop_count = 0;      /* ISR 缓冲满、帧非法或主循环未及时取走时累加 */
volatile uint16_t g_lora_rx_last_size = 0;       /* 最近一次提交的帧长度 */
volatile uint16_t g_lora_rx_copy_size = 0;       /* 拷贝到影子缓冲区的有效长度 */
volatile uint32_t g_lora_rx_pending = 0;         /* 置 1 表示主循环还有一帧待解析 */
volatile uint8_t g_lora_rx_shadow[256];          /* ISR 到任务侧的帧影子缓冲区 */

typedef struct
{
  uint32_t marker;
  uint32_t fault_type;
  uint32_t exc_return;
  uint32_t stacked_sp;
  uint32_t msp;
  uint32_t psp;
  uint32_t r0;
  uint32_t r1;
  uint32_t r2;
  uint32_t r3;
  uint32_t r12;
  uint32_t lr;
  uint32_t pc;
  uint32_t xpsr;
  uint32_t cfsr;
  uint32_t hfsr;
  uint32_t dfsr;
  uint32_t afsr;
  uint32_t mmfar;
  uint32_t bfar;
  uint32_t shcsr;
  uint32_t icsr;
  uint32_t current_tcb;
  uint32_t current_top_of_stack;
} FaultSnapshot_t;

volatile FaultSnapshot_t g_fault_snapshot;
volatile uint32_t g_fault_count = 0;

extern void * volatile pxCurrentTCB;
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN TD */

/* USER CODE END TD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN PFP */
void FaultCaptureC(uint32_t *stacked_sp, uint32_t exc_return, uint32_t fault_type);
/*
 * 启用 USART1 字节中断接收路径。
 * 先停 DMA、清状态，再打开 RXNE/IDLE/ERR 中断，适合按字节组短控制帧。
 */
void LoraUart1ByteRxStart(void);
/*
 * 暂停 USART1 接收中断并清掉残留字节。
 * 发送 LoRa 数据或切回轮询接收前调用，避免半包继续进入 ISR 状态机。
 */
void LoraUart1RxPause(void);
void LoraUart1RxResume(void);
/* 清空 ISR 接收状态机，下一字节重新等待帧头。 */
static void LoraUart1FrameReset(void);
/*
 * USART1 每收到一个字节就推进一次状态机。
 * 只有帧头和设备 ID 匹配后才继续缓存，防止串口噪声把缓冲区填满。
 */
static void LoraUart1FramePushByte(uint8_t byte);
/*
 * RXNE 字节流在 IDLE 中断处提交成帧。
 * ISR 里只做帧合法性判断和影子缓冲区拷贝，具体解析放到任务侧处理。
 */
static void LoraUart1CommitFrameFromIsr(void);
/* 判断下发帧中的阈值类型是否合法。 */
static uint8_t LoraUart1IsThresholdType(uint8_t type);

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
/* USART1 中断接收状态机只缓存一帧短命令，最长兼容帧为 11 字节。 */
#define LORA_ISR_RX_BUFFER_SIZE 16U

static volatile uint8_t g_lora_rx_isr_buf[LORA_ISR_RX_BUFFER_SIZE];
static volatile uint16_t g_lora_rx_isr_len = 0U;

/* 判断下发帧中的阈值类型是否合法。 */
static uint8_t LoraUart1IsThresholdType(uint8_t type)
{
  return (uint8_t)((type == LORA_THRESHOLD_TEMP) ||
                   (type == LORA_THRESHOLD_PH) ||
                   (type == LORA_THRESHOLD_TDS) ||
                   (type == LORA_THRESHOLD_TURB));
}

/* 清空 ISR 接收状态机，下一字节重新等待帧头。 */
static void LoraUart1FrameReset(void)
{
  g_lora_rx_isr_len = 0U;
}

/*
 * USART1 每收到一个字节就推进一次状态机。
 * 只有帧头和设备 ID 匹配后才继续缓存，防止串口噪声把缓冲区填满。
 */
static void LoraUart1FramePushByte(uint8_t byte)
{
  if (g_lora_rx_isr_len == 0U)
  {
    if (byte == LORA_FRAME_HEAD)
    {
      g_lora_rx_isr_buf[0] = byte;
      g_lora_rx_isr_len = 1U;
    }
    return;
  }

  if (g_lora_rx_isr_len == 1U)
  {
    if (byte != LORA_id)
    {
      if (byte == LORA_FRAME_HEAD)
      {
        g_lora_rx_isr_buf[0] = byte;
        g_lora_rx_isr_len = 1U;
      }
      else
      {
        g_lora_rx_isr_len = 0U;
      }
      return;
    }
  }

  if (g_lora_rx_isr_len < (uint16_t)sizeof(g_lora_rx_isr_buf))
  {
    g_lora_rx_isr_buf[g_lora_rx_isr_len++] = byte;
  }
  else
  {
    g_lora_rx_drop_count++;
    if (byte == LORA_FRAME_HEAD)
    {
      g_lora_rx_isr_buf[0] = byte;
      g_lora_rx_isr_len = 1U;
    }
    else
    {
      g_lora_rx_isr_len = 0U;
    }
  }
}

/*
 * RXNE 字节流在 IDLE 中断处提交成帧。
 * ISR 里只做帧合法性判断和影子缓冲区拷贝，具体解析放到任务侧处理。
 */
static void LoraUart1CommitFrameFromIsr(void)
{
  uint16_t frame_len = g_lora_rx_isr_len;
  uint8_t valid = 0U;

  if (frame_len < 2U)
  {
    g_lora_rx_isr_len = 0U;
    return;
  }

  if ((g_lora_rx_isr_buf[0] == LORA_FRAME_HEAD) &&
      (g_lora_rx_isr_buf[1] == LORA_id))
  {
    if ((frame_len == 4U) &&
        (g_lora_rx_isr_buf[2] == LORA_FRAME_POLL) &&
        (g_lora_rx_isr_buf[3] == LORA_FRAME_TAIL))
    {
      valid = 1U;
    }
    else if ((frame_len == 8U) &&
             LoraUart1IsThresholdType(g_lora_rx_isr_buf[2]) &&
             (g_lora_rx_isr_buf[7] == LORA_FRAME_TAIL))
    {
      valid = 1U;
    }
    else if ((frame_len == 11U) &&
             (g_lora_rx_isr_buf[10] == 0xFDU))
    {
      valid = 1U;
    }
  }

  g_lora_rx_event_count++;
  g_lora_rx_last_size = frame_len;
  g_lora_rx_last_event_type = (valid != 0U) ? 1U : 2U;

  /* 有效帧且任务侧空闲时，复制到影子缓冲区并置 pending 标志。 */
  if ((valid != 0U) && (g_lora_rx_pending == 0U))
  {
    uint16_t index;

    for (index = 0U; index < frame_len; index++)
    {
      g_lora_rx_shadow[index] = g_lora_rx_isr_buf[index];
    }

    g_lora_rx_copy_size = frame_len;
    g_lora_rx_pending = 1U;
  }
  else
  {
    g_lora_rx_drop_count++;
  }

  g_lora_rx_isr_len = 0U;
}

/*
 * 启用 USART1 字节中断接收路径。
 * 先停 DMA、清状态，再打开 RXNE/IDLE/ERR 中断，适合按字节组短控制帧。
 */
void LoraUart1ByteRxStart(void)
{
  (void)HAL_UART_DMAStop(&huart1);

  g_lora_rx_copy_size = 0U;
  g_lora_rx_pending = 0U;
  g_lora_rx_isr_len = 0U;

  __HAL_UART_CLEAR_IDLEFLAG(&huart1);
  __HAL_UART_CLEAR_OREFLAG(&huart1);
  __HAL_UART_CLEAR_NEFLAG(&huart1);
  __HAL_UART_CLEAR_FEFLAG(&huart1);

  __HAL_UART_ENABLE_IT(&huart1, UART_IT_IDLE);
  __HAL_UART_ENABLE_IT(&huart1, UART_IT_ERR);
  __HAL_UART_ENABLE_IT(&huart1, UART_IT_RXNE);
}
/*
 * 暂停 USART1 接收中断并清掉残留字节。
 * 发送 LoRa 数据或切回轮询接收前调用，避免半包继续进入 ISR 状态机。
 */
void LoraUart1RxPause(void)
{
  uint32_t guard = 32U;

  __HAL_UART_DISABLE_IT(&huart1, UART_IT_RXNE);
  __HAL_UART_DISABLE_IT(&huart1, UART_IT_IDLE);
  __HAL_UART_DISABLE_IT(&huart1, UART_IT_ERR);
  LoraUart1FrameReset();

  while ((__HAL_UART_GET_FLAG(&huart1, UART_FLAG_RXNE) != RESET) && (guard-- > 0U))
  {
    (void)huart1.Instance->RDR;
  }

  __HAL_UART_CLEAR_IDLEFLAG(&huart1);
  __HAL_UART_CLEAR_OREFLAG(&huart1);
  __HAL_UART_CLEAR_NEFLAG(&huart1);
  __HAL_UART_CLEAR_FEFLAG(&huart1);
}

void LoraUart1RxResume(void)
{
  /* 当前主流程采用轮询接收，恢复函数实际保持 USART1 接收中断关闭。 */
  LoraUart1RxPause();
}

void FaultCaptureC(uint32_t *stacked_sp, uint32_t exc_return, uint32_t fault_type)
{
  g_fault_count++;

  g_fault_snapshot.marker = 0xFA17FA17UL;
  g_fault_snapshot.fault_type = fault_type;
  g_fault_snapshot.exc_return = exc_return;
  g_fault_snapshot.stacked_sp = (uint32_t)stacked_sp;
  g_fault_snapshot.msp = __get_MSP();
  g_fault_snapshot.psp = __get_PSP();

  if (stacked_sp != NULL)
  {
    g_fault_snapshot.r0   = stacked_sp[0];
    g_fault_snapshot.r1   = stacked_sp[1];
    g_fault_snapshot.r2   = stacked_sp[2];
    g_fault_snapshot.r3   = stacked_sp[3];
    g_fault_snapshot.r12  = stacked_sp[4];
    g_fault_snapshot.lr   = stacked_sp[5];
    g_fault_snapshot.pc   = stacked_sp[6];
    g_fault_snapshot.xpsr = stacked_sp[7];
  }

  g_fault_snapshot.cfsr  = SCB->CFSR;
  g_fault_snapshot.hfsr  = SCB->HFSR;
  g_fault_snapshot.dfsr  = SCB->DFSR;
  g_fault_snapshot.afsr  = SCB->AFSR;
  g_fault_snapshot.mmfar = SCB->MMFAR;
  g_fault_snapshot.bfar  = SCB->BFAR;
  g_fault_snapshot.shcsr = SCB->SHCSR;
  g_fault_snapshot.icsr  = SCB->ICSR;
  g_fault_snapshot.current_tcb = (uint32_t)pxCurrentTCB;

  if ((((uint32_t)pxCurrentTCB & 0x3UL) == 0UL) && (pxCurrentTCB != NULL))
  {
    g_fault_snapshot.current_top_of_stack = *((uint32_t *)pxCurrentTCB);
  }
  else
  {
    g_fault_snapshot.current_top_of_stack = 0UL;
  }

  __disable_irq();
  if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0U)
  {
    __BKPT(0);
  }

  while (1)
  {
  }
}


 

/* USER CODE END 0 */

/* External variables --------------------------------------------------------*/
/* TIM1 no longer used as HAL timebase under Scheme A */

/* USER CODE BEGIN EV */

/* USER CODE END EV */

/******************************************************************************/
/*           Cortex-M4 Processor Interruption and Exception Handlers          */
/******************************************************************************/
/**
  * @brief This function handles Non maskable interrupt.
  */
void NMI_Handler(void)
{
  /* USER CODE BEGIN NonMaskableInt_IRQn 0 */

  /* USER CODE END NonMaskableInt_IRQn 0 */
  /* USER CODE BEGIN NonMaskableInt_IRQn 1 */
   while (1)
  {
  }
  /* USER CODE END NonMaskableInt_IRQn 1 */
}

/**
  * @brief This function handles Hard fault interrupt.
  */
__asm void HardFault_Handler(void)
{
  IMPORT FaultCaptureC
  TST LR, #4
  ITE EQ
  MRSEQ R0, MSP
  MRSNE R0, PSP
  MOV R1, LR
  MOVS R2, #1
  B FaultCaptureC
}

/**
  * @brief This function handles Memory management fault.
  */
__asm void MemManage_Handler(void)
{
  IMPORT FaultCaptureC
  TST LR, #4
  ITE EQ
  MRSEQ R0, MSP
  MRSNE R0, PSP
  MOV R1, LR
  MOVS R2, #2
  B FaultCaptureC
}

/**
  * @brief This function handles Prefetch fault, memory access fault.
  */
__asm void BusFault_Handler(void)
{
  IMPORT FaultCaptureC
  TST LR, #4
  ITE EQ
  MRSEQ R0, MSP
  MRSNE R0, PSP
  MOV R1, LR
  MOVS R2, #3
  B FaultCaptureC
}

/**
  * @brief This function handles Undefined instruction or illegal state.
  */
__asm void UsageFault_Handler(void)
{
  IMPORT FaultCaptureC
  TST LR, #4
  ITE EQ
  MRSEQ R0, MSP
  MRSNE R0, PSP
  MOV R1, LR
  MOVS R2, #4
  B FaultCaptureC
}

/**
  * @brief This function handles Debug monitor.
  */
void DebugMon_Handler(void)
{
  /* USER CODE BEGIN DebugMonitor_IRQn 0 */

  /* USER CODE END DebugMonitor_IRQn 0 */
  /* USER CODE BEGIN DebugMonitor_IRQn 1 */

  /* USER CODE END DebugMonitor_IRQn 1 */
}

/******************************************************************************/
/* STM32G4xx Peripheral Interrupt Handlers                                    */
/* Add here the Interrupt Handlers for the used peripherals.                  */
/* For the available peripheral interrupt handler names,                      */
/* please refer to the startup file (startup_stm32g4xx.s).                    */
/******************************************************************************/

/**
  * @brief This function handles TIM1 update interrupt and TIM16 global interrupt.
  */
void TIM1_UP_TIM16_IRQHandler(void)
{
  /* USER CODE BEGIN TIM1_UP_TIM16_IRQn 0 */

  /* USER CODE END TIM1_UP_TIM16_IRQn 0 */
  /* Scheme A: HAL timebase uses SysTick; keep handler empty */
  /* USER CODE BEGIN TIM1_UP_TIM16_IRQn 1 */

  /* USER CODE END TIM1_UP_TIM16_IRQn 1 */
}

/**
  * @brief This function handles DMA1 channel2 global interrupt.
  */
void DMA1_Channel2_IRQHandler(void)
{
  HAL_DMA_IRQHandler(&hdma_usart1_rx);
}

/**
  * @brief This function handles USART1 global interrupt.
  */
void USART1_IRQHandler(void)
{
  /* USART1_IRQHandler 只处理 LoRa 串口：先处理硬件错误，再收字节，最后用 IDLE 判断一帧结束。 */
  uint32_t isrflags = READ_REG(huart1.Instance->ISR);
  uint32_t cr1its = READ_REG(huart1.Instance->CR1);
  uint32_t cr3its = READ_REG(huart1.Instance->CR3);

  /* 溢出错误说明接收侧没有及时读走 RDR，当前半帧不再可信，直接复位状态机。 */
  if (((isrflags & USART_ISR_ORE) != 0U) && ((cr3its & USART_CR3_EIE) != 0U))
  {
    __HAL_UART_CLEAR_OREFLAG(&huart1);
    g_uart1_error_count++;
    g_uart1_last_error = HAL_UART_ERROR_ORE;
    LoraUart1FrameReset();
  }

  /* 帧错误和噪声错误多由波特率、接线或模块忙状态引起，同样丢弃当前半帧。 */
  if (((isrflags & USART_ISR_FE) != 0U) && ((cr3its & USART_CR3_EIE) != 0U))
  {
    __HAL_UART_CLEAR_FEFLAG(&huart1);
    g_uart1_error_count++;
    g_uart1_last_error = HAL_UART_ERROR_FE;
    LoraUart1FrameReset();
  }

  if (((isrflags & USART_ISR_NE) != 0U) && ((cr3its & USART_CR3_EIE) != 0U))
  {
    __HAL_UART_CLEAR_NEFLAG(&huart1);
    g_uart1_error_count++;
    g_uart1_last_error = HAL_UART_ERROR_NE;
    LoraUart1FrameReset();
  }

  /* RXNE 置位表示 RDR 中还有未读字节，这里一次性读空并喂给状态机。 */
  while (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_RXNE) != RESET)
  {
    uint8_t rx_byte = (uint8_t)(huart1.Instance->RDR & 0xFFU);
    LoraUart1FramePushByte(rx_byte);
  }

  /* IDLE 表示一段时间没有新字节，用它作为短帧结束标志。 */
  if ((__HAL_UART_GET_FLAG(&huart1, UART_FLAG_IDLE) != RESET) &&
      ((cr1its & USART_CR1_IDLEIE) != 0U))
  {
    __HAL_UART_CLEAR_IDLEFLAG(&huart1);
    LoraUart1CommitFrameFromIsr();
  }
}

/* ReceiveToIdle 回调目前保留为空，主接收逻辑已改为轮询/字节状态机。 */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
  (void)huart;
  (void)Size;
}

/* 发送完成回调用于统计 USART1 发送完成次数，便于判断是否真的进入过发送中断。 */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
  if (huart == &huart1) {
    g_uart1_tx_isr_count++;
  }
}

/* HAL 错误回调兜底记录错误码；不要在中断里 printf，避免阻塞。 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
  if (huart == &huart1) {
    g_uart1_error_count++;
    g_uart1_last_error = huart->ErrorCode;
    LoraUart1FrameReset();
    /* 不在 ISR 中打印，避免阻塞；错误信息由任务侧读取处理。 */
  }
}

/* USER CODE BEGIN 1 */

/* USER CODE END 1 */




