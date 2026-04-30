#include "lora.h"
#include "semphr.h"
#include "task.h"
#include <string.h>
#include <stdio.h>

extern uint8_t uart1_rx_buf[256];
extern volatile uint16_t g_lora_rx_copy_size;
extern volatile uint32_t g_lora_rx_pending;
extern volatile uint8_t g_lora_rx_shadow[256];
extern volatile uint32_t g_uart1_error_count;
extern volatile uint32_t g_uart1_last_error;
extern volatile uint32_t g_lora_rx_event_count;
extern volatile uint32_t g_lora_rx_last_event_type;
extern volatile uint32_t g_lora_rx_drop_count;
extern volatile uint16_t g_lora_rx_last_size;

/* 调试开关默认关闭，避免串口打印影响实时收发。 */
#ifndef LORA_DEBUG
#define LORA_DEBUG 0
#endif

/*
 * 初始化 LoRa 模块工作模式。
 * 当前节点只使用透明传输模式，M0/M1 均拉低后等待模块稳定。
 */
int lora_init(void)
{
    LORA_M0(0);
    LORA_M1(0);
    vTaskDelay(pdMS_TO_TICKS(2000));
    return 1;
}

/* 发送缓冲区按当前上传帧长度预留，所有 float 直接按小端内存格式写入。 */
static uint8_t lora_tx_buf[48];
static size_t lora_tx_len = 0;

volatile uint32_t g_lora_tx_request_count = 0;
volatile uint32_t g_lora_tx_ok_count = 0;
volatile uint32_t g_lora_tx_busy_count = 0;
volatile uint32_t g_lora_tx_timeout_count = 0;
volatile uint32_t g_lora_tx_aux_timeout_count = 0;
volatile uint32_t g_lora_tx_last_hal_status = 0;
volatile uint32_t g_lora_tx_last_len = 0;
volatile uint32_t g_lora_send_pending = 0;

/* 向发送帧追加一个 float，并防止越界写入发送缓冲区。 */
static void lora_append_float(size_t *index, float value)
{
    if ((*index + sizeof(value)) > sizeof(lora_tx_buf)) {
        return;
    }

    memcpy(&lora_tx_buf[*index], &value, sizeof(value));
    *index += sizeof(value);
}

/*
 * 组装并发送节点上传帧。
 * 帧内容包括 LoRa 定点头、应用层帧头、设备 ID、4 路水质数据、4 个阈值和帧尾。
 */
void lora_send_data(void)
{
    HAL_StatusTypeDef tx_status;
    size_t index = 0;
    float thresholdValues[4];

    /* LoRa 模块定点传输头：目标地址高字节、低字节和信道。 */
    lora_tx_buf[index++] = LORA_ADDRESS_NODE_HIGH;
    lora_tx_buf[index++] = LORA_ADDRESS_NODE_LOW;
    lora_tx_buf[index++] = LORA_XINDAO;
    /* 应用层帧头和设备 ID，网关用它识别节点数据帧。 */
    lora_tx_buf[index++] = LORA_zhentou1;
    lora_tx_buf[index++] = LORA_zhentou2;
    lora_tx_buf[index++] = LORA_id;

    {
        /* 上传数据顺序：TDS、浊度、温度、pH。 */
        float sensorValues[4] = {
            sensorData.tds_Value,
            sensorData.TU_Value,
            sensorData.temp,
            sensorData.pH_Value
        };

        for (int i = 0; i < 4; i++) {
            lora_append_float(&index, sensorValues[i]);
        }
    }

    /* 上传阈值顺序：pH、温度、TDS、浊度，与网关解析顺序保持一致。 */
    thresholdValues[0] = sensorThresholds.pH_threshold;
    thresholdValues[1] = sensorThresholds.temp_threshold;
    thresholdValues[2] = sensorThresholds.tds_threshold;
    thresholdValues[3] = sensorThresholds.TU_threshold;

    for (int i = 0; i < 4; i++) {
        lora_append_float(&index, thresholdValues[i]);
    }

    if (index + 2U <= sizeof(lora_tx_buf)) {
        lora_tx_buf[index++] = LORA_zhwei1;
        lora_tx_buf[index++] = LORA_zhwei2;
    }
    lora_tx_len = index;

    g_lora_tx_request_count++;
    g_lora_tx_last_len = (uint32_t)lora_tx_len;

#if LORA_DEBUG
    // printf("LoRa Sending Data (%u bytes)\r\n", (unsigned)lora_tx_len);
#endif

    /* 发送前等待 AUX 释放，避免模块忙时直接写串口导致丢帧。 */
    {
        TickType_t start = xTaskGetTickCount();
        while (LORA_AUX == GPIO_PIN_RESET) {
            vTaskDelay(pdMS_TO_TICKS(5));
            if ((xTaskGetTickCount() - start) > pdMS_TO_TICKS(500)) {
                g_lora_tx_aux_timeout_count++;
                break;
            }
        }
    }

    /* 清溢出标志后阻塞发送；统计结果供调试观察。 */
    __HAL_UART_CLEAR_OREFLAG(&huart1);
    tx_status = HAL_UART_Transmit(&huart1, lora_tx_buf, (uint16_t)lora_tx_len, 200);
    /* 发送完成后再次清除溢出标志，避免影响下一轮轮询接收。 */
    __HAL_UART_CLEAR_OREFLAG(&huart1);
    g_lora_tx_last_hal_status = (uint32_t)tx_status;

    if (tx_status == HAL_OK) {
        g_lora_tx_ok_count++;
    } else if (tx_status == HAL_TIMEOUT) {
        g_lora_tx_timeout_count++;
    } else {
        g_lora_tx_busy_count++;
    }
}

/* 根据网关下发的阈值类型更新本地阈值结构体。 */
static void lora_update_threshold(uint8_t threshold_type, float value)
{
    switch (threshold_type) {
        case LORA_THRESHOLD_TEMP:
            sensorThresholds.temp_threshold = value;
            break;
        case LORA_THRESHOLD_PH:
            sensorThresholds.pH_threshold = value;
            break;
        case LORA_THRESHOLD_TDS:
            sensorThresholds.tds_threshold = value;
            break;
        case LORA_THRESHOLD_TURB:
            sensorThresholds.TU_threshold = value;
            break;
        default:
            break;
    }
}

/* 轮询接收状态机缓存。当前最长兼容帧为 11 字节，预留 16 字节。 */
static uint8_t lora_poll_rx_buf[16];
static uint16_t lora_poll_rx_len = 0U;

/* 丢弃当前半包，下一字节重新从帧头开始同步。 */
static void lora_poll_frame_reset(void)
{
    lora_poll_rx_len = 0U;
}

/*
 * 轮询接收状态机收齐一帧后调用。
 * 这里识别轮询帧、单项阈值帧和旧版双阈值帧。
 */
static void lora_poll_commit_frame(void)
{
    uint16_t frame_len = lora_poll_rx_len;

    g_lora_rx_last_size = frame_len;

    /* 网关轮询帧：节点收到后立即回传当前水质数据。 */
    if ((frame_len == 4U) &&
        (lora_poll_rx_buf[0] == LORA_FRAME_HEAD) &&
        (lora_poll_rx_buf[1] == LORA_id) &&
        (lora_poll_rx_buf[2] == LORA_FRAME_POLL) &&
        (lora_poll_rx_buf[3] == LORA_FRAME_TAIL)) {
        g_lora_rx_last_event_type = 1U;
        lora_poll_frame_reset();
        lora_send_data();
        return;
    }

    /* 新版单项阈值帧：一次只更新一个阈值。 */
    if ((frame_len == 8U) &&
        (lora_poll_rx_buf[0] == LORA_FRAME_HEAD) &&
        (lora_poll_rx_buf[1] == LORA_id) &&
        (lora_poll_rx_buf[7] == LORA_FRAME_TAIL)) {
        float threshold_value = 0.0f;
        memcpy(&threshold_value, &lora_poll_rx_buf[3], sizeof(threshold_value));
        g_lora_rx_last_event_type = 1U;
        lora_update_threshold(lora_poll_rx_buf[2], threshold_value);
        lora_poll_frame_reset();
        return;
    }

    /* 旧版兼容帧：一次下发 pH 和浊度两个阈值。 */
    if ((frame_len == 11U) &&
        (lora_poll_rx_buf[0] == LORA_FRAME_HEAD) &&
        (lora_poll_rx_buf[1] == LORA_id) &&
        (lora_poll_rx_buf[10] == 0xFDU)) {
        float new_ph_th;
        float new_tu_th;
        memcpy(&new_ph_th, &lora_poll_rx_buf[2], sizeof(new_ph_th));
        memcpy(&new_tu_th, &lora_poll_rx_buf[6], sizeof(new_tu_th));
        g_lora_rx_last_event_type = 1U;
        lora_update_threshold(LORA_THRESHOLD_PH, new_ph_th);
        lora_update_threshold(LORA_THRESHOLD_TURB, new_tu_th);
        lora_poll_frame_reset();
        return;
    }

    g_lora_rx_last_event_type = 2U;
    g_lora_rx_drop_count++;
    lora_poll_frame_reset();
}

/*
 * 轮询接收状态机入口。
 * 每收到 1 字节就推进一次，只有帧头和设备 ID 都匹配后才继续缓存。
 */
static void lora_poll_push_byte(uint8_t byte)
{
    if (lora_poll_rx_len == 0U) {
        if (byte == LORA_FRAME_HEAD) {
            lora_poll_rx_buf[0] = byte;
            lora_poll_rx_len = 1U;
        }
        return;
    }

    if (lora_poll_rx_len == 1U) {
        if (byte != LORA_id) {
            lora_poll_frame_reset();
            if (byte == LORA_FRAME_HEAD) {
                lora_poll_rx_buf[0] = byte;
                lora_poll_rx_len = 1U;
            }
            return;
        }
    }

    if (lora_poll_rx_len < sizeof(lora_poll_rx_buf)) {
        lora_poll_rx_buf[lora_poll_rx_len++] = byte;
    } else {
        g_lora_rx_drop_count++;
        lora_poll_frame_reset();
        return;
    }

    if (((lora_poll_rx_len == 4U) && (lora_poll_rx_buf[2] == LORA_FRAME_POLL) && (lora_poll_rx_buf[3] == LORA_FRAME_TAIL)) ||
        ((lora_poll_rx_len == 8U) &&
         ((lora_poll_rx_buf[2] == LORA_THRESHOLD_TEMP) ||
          (lora_poll_rx_buf[2] == LORA_THRESHOLD_PH) ||
          (lora_poll_rx_buf[2] == LORA_THRESHOLD_TDS) ||
          (lora_poll_rx_buf[2] == LORA_THRESHOLD_TURB))) ||
        (lora_poll_rx_len == 11U)) {
        lora_poll_commit_frame();
    }
}

/*
 * 轮询读取 1 个 LoRa 串口字节。
 * RTOS 运行期间使用该路径，避免 USART1 接收中断和 DMA 与发送流程互相抢占。
 */
void lora_poll_receive_once(uint32_t timeout_ms)
{
    uint8_t rx_byte = 0U;
    HAL_StatusTypeDef status;

    status = HAL_UART_Receive(&huart1, &rx_byte, 1U, timeout_ms);
    if (status == HAL_OK) {
        g_lora_rx_event_count++;
        lora_poll_push_byte(rx_byte);
    } else if (status != HAL_TIMEOUT) {
        g_uart1_error_count++;
        g_uart1_last_error = huart1.ErrorCode;
        lora_poll_frame_reset();
        (void)HAL_UART_AbortReceive(&huart1);
    }
}
/*
 * 旧的整帧解析入口，供 ReceiveToIdle/中断路径保留兼容。
 * 当前主流程使用 lora_poll_receive_once()，这里不主动发送，只设置待发送标志或更新阈值。
 */
void lora_recv(void)
{
    uint16_t rx_size = g_lora_rx_copy_size;
    const uint8_t *rx = (const uint8_t *)g_lora_rx_shadow;

    if ((rx_size >= 4U) &&
        (rx[0] == LORA_FRAME_HEAD) && (rx[1] == LORA_id) &&
        (rx[2] == LORA_FRAME_POLL) && (rx[3] == LORA_FRAME_TAIL)) {
        taskENTER_CRITICAL();
        if (g_lora_send_pending < 0xFFFFFFFFU) {
            g_lora_send_pending++;
        }
        taskEXIT_CRITICAL();
    } else if ((rx_size >= 8U) &&
               (rx[0] == LORA_FRAME_HEAD) && (rx[1] == LORA_id) &&
               (rx[7] == LORA_FRAME_TAIL)) {
        float threshold_value = 0.0f;
        memcpy(&threshold_value, &rx[3], sizeof(threshold_value));
        lora_update_threshold(rx[2], threshold_value);
    } else if ((rx_size >= 11U) &&
               (rx[0] == LORA_FRAME_HEAD) && (rx[1] == LORA_id) &&
               (rx[10] == 0xFD)) {
        float new_ph_th;
        float new_tu_th;
        memcpy(&new_ph_th, &rx[2], sizeof(new_ph_th));
        memcpy(&new_tu_th, &rx[6], sizeof(new_tu_th));
        lora_update_threshold(LORA_THRESHOLD_PH, new_ph_th);
        lora_update_threshold(LORA_THRESHOLD_TURB, new_tu_th);
    }

    g_lora_rx_pending = 0U;
}
