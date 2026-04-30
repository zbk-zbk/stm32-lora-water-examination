#ifndef __LORA_H__
#define __LORA_H__

#include "stm32g4xx_hal.h"
#include "usart.h"
#include "sensor.h"
#include "FreeRTOS.h"
#include "semphr.h" 
/*
 * LoRa 帧设计说明：
 * 1. 模块采用定点传输，发送时先写目标地址高字节、目标地址低字节和信道号。
 *    当前节点发往网关的目标地址为 0x0002，信道为 0x17，节点设备 ID 为 0x01。
 *
 * 2. 节点上传数据帧格式：
 *    [AddrH][AddrL][Channel][0xFF][0xFE][DeviceID]
 *    [TDS(float)][Turbidity(float)][Temperature(float)][pH(float)]
 *    [pH阈值(float)][温度阈值(float)][TDS阈值(float)][浊度阈值(float)]
 *    [0xFD][0xFC]
 *    其中前 3 字节是 LoRa 模块定点传输头，0xFF/0xFE 是应用层帧头，0xFD/0xFC 是帧尾。
 *
 * 3. 网关轮询节点帧格式：
 *    [0xFF][DeviceID][0x01][0xFE]
 *    节点收到后立即采集当前缓存的水质数据并回传。
 *
 * 4. 网关单项阈值下发格式：
 *    [0xFF][DeviceID][ThresholdType][Value(float)][0xFE]
 *    ThresholdType: 0x01=温度，0x02=pH，0x03=TDS，0x04=浊度。
 *
 * 5. 兼容旧版阈值下发格式：
 *    [0xFF][DeviceID][pH阈值(float)][浊度阈值(float)][0xFD]
 *    该格式只更新 pH 和浊度阈值，保留是为了兼容旧网关程序。
 *
 * 6. LoRa 模块模式：M0=0/M1=0 为传输模式；M0=0/M1=1 为配置模式。
 */ 
#define LORA_ADDRESS_NODE_HIGH    0x00
#define LORA_ADDRESS_NODE_LOW     0x02
#define LORA_XINDAO 0x17
#define LORA_id 0x01
#define LORA_zhentou1 0XFF
#define LORA_zhentou2 0XFE
#define LORA_zhwei1 0XFD
#define LORA_zhwei2 0XFC

#define LORA_FRAME_HEAD         0xFF
#define LORA_FRAME_TAIL         0xFE
#define LORA_FRAME_POLL         0x01
#define LORA_THRESHOLD_TEMP     0x01
#define LORA_THRESHOLD_PH       0x02
#define LORA_THRESHOLD_TDS      0x03
#define LORA_THRESHOLD_TURB     0x04
#define LORA_M0(x) HAL_GPIO_WritePin(GPIOB,GPIO_PIN_6,(GPIO_PinState)x)
#define LORA_M1(x) HAL_GPIO_WritePin(GPIOB,GPIO_PIN_7,(GPIO_PinState)x)
#define LORA_AUX  HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_8)
// typedef struct uart1_buffer{
//  uint8_t buffer[256];
//      int32_t rd;
//      int32_t wr;
// } uart1_buffer;
// extern uart1_buffer lora_uart1_buffer;

extern volatile uint32_t g_lora_tx_request_count;
extern volatile uint32_t g_lora_tx_ok_count;
extern volatile uint32_t g_lora_tx_busy_count;
extern volatile uint32_t g_lora_tx_timeout_count;
extern volatile uint32_t g_lora_tx_aux_timeout_count;
extern volatile uint32_t g_lora_tx_last_hal_status;
extern volatile uint32_t g_lora_tx_last_len;
extern volatile uint32_t g_lora_rx_pending;
extern volatile uint32_t g_lora_send_pending;

int lora_init(void);
void lora_send_data(void);
void lora_recv(void);
void lora_poll_receive_once(uint32_t timeout_ms);
void LoraUart1ByteRxStart(void);
void LoraUart1RxPause(void);
void LoraUart1RxResume(void);



#endif
