#include "stm32g0xx_hal.h"    
#include "main.h"
#include "clock.h"            
#include "usart.h"            
#include "lora.h"	         
#include "crc.h"   
#include "timer.h"         
#include "wifi_cat1.h"
#include "key_capture.h"  
#include "mqtt.h"  
#include "string.h"
#include "stdio.h"

Sys_CB  SysCB;                                               //用于保存系统参数的结构体
uint8_t state=0;
uint32_t Poll_Timer = 0;
uint8_t Poll_ID = 1;
char DeviceNameBuff[SUN_NUMBER+1][64]=                       //设备名称数组
{
GW_DEVICENAME,	                                             //网关
SUB1_PDEVICENAME,                                            //子设备1
SUB2_PDEVICENAME,                                            //子设备2
SUB3_PDEVICENAME,                                            //子设备3
};
static char g_subdevice_post_json[512];

int main(void) 
{    		
	uint16_t i;

	HAL_Init();                                              //初始化HAL
	CLock_Init();                                            //初始化时钟
	CRC16_ModbusInit();                                      //初始化CRC Modbus模式，生成多项式0x8005，初始值0xFFFF，用于数据校验
	U1_Init(921600);                                         //初始化串口1
	U4_Init(921600);                                         //初始化串口4，用于连接WiFi模块
	U2_Init(921600);                                   //初始化串口2，用于连接4G Cat1模块
	WiFi_Cat1_InitGPIO();                                    //初始化WiFi和4G Cat1模块控制IO
	MQTT_Init();                               //初始化MQTT参数
	KEY_Capture_Init();                                      //按键捕获初始化，用于触发WiFi配网
	TIM3_Init(2000,64000);                                   //定时器3定时2s，用于LoRa等待子设备回复超时计时
	TIM6_Init(200,64000);                                    //初始化定时器6，用于WiFi连接超时计时
	LoRa_Init();                                            //初始化LoRa模块
	WiFi_Reset();
	HAL_TIM_Base_Stop_IT(&tim6);
	__HAL_TIM_SET_COUNTER(&tim6,0);
	tim6_flag = 0;
	HAL_TIM_Base_Start_IT(&tim6); 
  
	
	while(1){ 	
		
		/*-----------------------------------------------------------------------------------------*/  
		/*                             串 口 3 接 收 数 据                             */
		/*-----------------------------------------------------------------------------------------*/
if(U3_CB.RxOUT != U3_CB.RxIN){                                                                                    //串口3接收缓冲 OUT指针 和 IN指针不等，进if，说明串口3接收缓冲区有数据，需要查看	   																																																																												
			u1_printf("LoRa模块本次接收%d字节数据\r\n",U3_CB.RxOUT->e - U3_CB.RxOUT->s);                                  //打印LoRa本次接收的数据长度
			for(i=0;i<(U3_CB.RxOUT->e - U3_CB.RxOUT->s);i++)                                                              //循环输出接收的数据
				u1_printf("%02x ",U3_CB.RxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			/* 优先尝试解析子设备37字节数据帧，并上报四个传感值和四个阈值到平台 */
			{
				uint8_t *buf = U3_CB.RxOUT->s;
				uint16_t len = U3_CB.RxOUT->e - U3_CB.RxOUT->s;
				int handled = 0;
				if(len >= 37){
					/* 查找帧头 0xFF 0xFE */
					int start = -1;
					for(int k=0;k<=len-2;k++){
						if(buf[k] == 0xFF && buf[k+1] == 0xFE){ start = k; break; }
					}
					if(start >= 0){
                        /* 帧格式: [FF][FE][DeviceID][4个实时值][4个阈值][FD][FC] */
                        uint8_t dev_id = buf[start+2];
                        int data_pos = start + 3;
                        
                        /* 校验帧尾: 0xFD 0xFC */
                        if(len - data_pos >= 34 && buf[data_pos+32] == 0xFD && buf[data_pos+33] == 0xFC){
                            float tds, tur, temp, ph;
                            float ph_threshold, temp_threshold, tds_threshold, tu_threshold;
                            memcpy(&tds,  &buf[data_pos + 0],  4);
                            memcpy(&tur,  &buf[data_pos + 4],  4);
                            memcpy(&temp, &buf[data_pos + 8],  4);
                            memcpy(&ph,   &buf[data_pos + 12], 4);
                            memcpy(&ph_threshold,   &buf[data_pos + 16], 4);
                            memcpy(&temp_threshold, &buf[data_pos + 20], 4);
                            memcpy(&tds_threshold,  &buf[data_pos + 24], 4);
                            memcpy(&tu_threshold,   &buf[data_pos + 28], 4);
                            
                            if(dev_id >= 1 && dev_id <= SUN_NUMBER){
                                Ph_Threshold[dev_id] = ph_threshold;
                                Temp_Threshold[dev_id] = temp_threshold;
                                TDS_Threshold[dev_id] = tds_threshold;
                                TU_Threshold[dev_id] = tu_threshold;
                            }
                            
                            char *pDeviceName = SUB1_PDEVICENAME;
                            if(dev_id >= 1 && dev_id <= 3) {
                                pDeviceName = DeviceNameBuff[dev_id];
                            }
                                            
                            char *json = g_subdevice_post_json;
                            /* 网关批量上传JSON */
                            snprintf(json, sizeof(g_subdevice_post_json), 
                                "{\"id\":\"1\",\"version\":\"1.0\",\"params\":[{\"identity\":{\"productID\":\"%s\",\"deviceName\":\"%s\"},\"properties\":{\"tds\":{\"value\":%.2f},\"turbidity\":{\"value\":%.1f},\"temperuature\":{\"value\":%.1f},\"ph\":{\"value\":%.1f},\"ph_Threshold\":{\"value\":%.1f},\"temp_Threshold\":{\"value\":%.1f},\"tds_Threshold\":{\"value\":%.2f},\"TU_Threshold\":{\"value\":%.1f}}}]}",
                                SUB_PRODUCTID, pDeviceName, tds, tur, temp, ph,
                                ph_threshold, temp_threshold, tds_threshold, tu_threshold);
                                            
                            
                            if(dev_id >= 1 && dev_id <= SUN_NUMBER){
                                lora.timeout[dev_id] = HAL_GetTick();
                                if((SysCB.SysEventFlag&CONNECT_MQTT) && (lora.online[dev_id] == 0)){
                                    u1_printf("ID:%d 上线\r\n", dev_id);
                                    WiFi_Cat1_SubOnline(dev_id, 1);
                                    lora.online[dev_id] = 1;
                                }
                            }

                            if(SysCB.SysEventFlag&CONNECT_MQTT){
                                WiFi_Cat1_SubDataPost((unsigned char*)json);
                            }

                            handled = 1;
                        }
                    }
					}
				if(!handled){
					if(lora.sta == 0)                                                                                             //lora.sta等于0，表示处于配置状态
						LoRa_ConfigData(U3_CB.RxOUT->s,U3_CB.RxOUT->e - U3_CB.RxOUT->s);                                          //处理LoRa配置状态返回数据
					else if(lora.sta == 1)                                                                                        //lora.sta等于1，表示处于传输状态
						LoRa_TransData(U3_CB.RxOUT->s,U3_CB.RxOUT->e - U3_CB.RxOUT->s);                                           //处理LoRa传输状态接收数据
				}
			}
			U3_CB.RxOUT ++;                                                                                               //串口3接收缓冲区OUT指针后移一项
			if(U3_CB.RxOUT == &U3_CB.se_RxBuff[RX_NUM-1])                                                                 //如果OUT指针到达接收缓冲区末尾，则需要回绕
				U3_CB.RxOUT = &U3_CB.se_RxBuff[0];                                                                        //串口3接收缓冲区OUT指针回绕到第0项
		}
		/*-----------------------------------------------------------------------------------------*/  
		/*                              串 口 3 发 送 数 据                              */
		/*-----------------------------------------------------------------------------------------*/
		if((U3_CB.TxOUT != U3_CB.TxIN)&&(U3_CB.TxCpltflag == 0)&&(LoRa_AUX == 1)){                                        //串口3发送缓冲 OUT指针 和 IN指针不等 且 发送空闲（DMA发送空闲） 且 LoRa_AUX是高电平（模块空闲），说明发送缓冲区有数据，且可以发送         		             					   						
		    u1_printf("LoRa模块本次发送%d字节数据\r\n",U3_CB.TxOUT->e - U3_CB.TxOUT->s + 1);                              //打印LoRa本次发送的数据长度
			for(i=0;i<(U3_CB.TxOUT->e - U3_CB.TxOUT->s + 1);i++)                                                          //循环输出发送的数据
				u1_printf("%02x ",U3_CB.TxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			if(HAL_UART_Transmit_DMA(&U3_CB.USART_Handler,U3_CB.TxOUT->s,U3_CB.TxOUT->e - U3_CB.TxOUT->s + 1)== HAL_OK){  //启动DMA发送，成功则进入if
				U3_CB.TxCpltflag |= (TX_STA_DMA | TX_STA_ACK);                                                            //标记DMA发送中，并需要等待节点应答
				HAL_TIM_Base_Start_IT(&tim3);                                                                             //启动定时器3，用于节点应答超时计时
				U3_CB.TxOUT ++;                                                                                           //串口3发送缓冲区OUT指针后移一项
				if(U3_CB.TxOUT == &U3_CB.se_TxBuff[TX_NUM-1])                                                             //如果OUT指针到达发送缓冲区末尾，则需要回绕
					U3_CB.TxOUT = &U3_CB.se_TxBuff[0];                                                                    //串口3发送缓冲区OUT指针回绕到第0项
			}			
		}
		/*-----------------------------------------------------------------------------------------*/  
		/*                             串 口 2 接 收 数 据                             */
		/*-----------------------------------------------------------------------------------------*/
		if(U2_CB.RxOUT != U2_CB.RxIN){                                                                                    //串口2接收缓冲 OUT指针 和 IN指针不等 ，是空闲状态，进if，说明串口2接收缓冲区有数据，需要查看		   					   						
			u1_printf("4G Cat1模块本次接收%d字节数据\r\n",U2_CB.RxOUT->e - U2_CB.RxOUT->s);                               //打印4G Cat1本次接收的数据长度
			for(i=0;i<(U2_CB.RxOUT->e - U2_CB.RxOUT->s);i++)                                                              //循环输出接收的数据
				u1_printf("%02x ",U2_CB.RxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			if(SysCB.SysEventFlag&CONNECT_CAT1){                                                                          //已连接服务器，进入if分支
				Server_ProcessData(U2_CB.RxOUT->s,U2_CB.RxOUT->e - U2_CB.RxOUT->s);                                       //处理接收到的服务器数据
			}else{                                                                                                        //未连接服务器，进入else分支
				Cat1_ProcessData(U2_CB.RxOUT->s,U2_CB.RxOUT->e - U2_CB.RxOUT->s);                                         //处理接收到的4G Cat1模块数据
			}
			U2_CB.RxOUT ++;                                                                                               //串口2接收缓冲区OUT指针后移一项
			if(U2_CB.RxOUT == &U2_CB.se_RxBuff[RX_NUM-1])                                                                 //如果OUT指针到达接收缓冲区末尾，则需要回绕
				U2_CB.RxOUT = &U2_CB.se_RxBuff[0];                                                                        //串口2接收缓冲区OUT指针回绕到第0项
		}
		/*-----------------------------------------------------------------------------------------*/  
		/*                              串 口 2 发 送 数 据                              */
		/*-----------------------------------------------------------------------------------------*/
		if((U2_CB.TxOUT != U2_CB.TxIN)&&(U2_CB.TxCpltflag == 0)){                                                         //串口2发送缓冲 OUT指针 和 IN指针不等 且 发送空闲（DMA发送空闲），说明发送缓冲区有数据，且可以发送         		             					   						
		    u1_printf("4G Cat1模块本次发送%d字节数据\r\n",U2_CB.TxOUT->e - U2_CB.TxOUT->s + 1);                           //打印4G Cat1本次发送的数据长度
			for(i=0;i<(U2_CB.TxOUT->e - U2_CB.TxOUT->s + 1);i++)                                                          //循环输出发送的数据
				u1_printf("%02x ",U2_CB.TxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			if(HAL_UART_Transmit_DMA(&U2_CB.USART_Handler,U2_CB.TxOUT->s,U2_CB.TxOUT->e - U2_CB.TxOUT->s + 1)== HAL_OK){  //启动DMA发送，成功则进入if
				U2_CB.TxCpltflag |= TX_STA_DMA;                                                                           //标记DMA发送中
				U2_CB.TxOUT ++;                                                                                           //串口2发送缓冲区OUT指针后移一项
				if(U2_CB.TxOUT == &U2_CB.se_TxBuff[TX_NUM-1])                                                             //如果OUT指针到达发送缓冲区末尾，则需要回绕
					U2_CB.TxOUT = &U2_CB.se_TxBuff[0];                                                                    //串口2发送缓冲区OUT指针回绕到第0项
			}			
		}		
		/*-----------------------------------------------------------------------------------------*/  
		/*                             串 口 4 接 收 数 据                             */
		/*-----------------------------------------------------------------------------------------*/
		if(U4_CB.RxOUT != U4_CB.RxIN){                                                                                    //串口4接收缓冲 OUT指针 和 IN指针不等，进if，说明串口4接收缓冲区有数据，需要查看		   					   						
			u1_printf("WiFi模块本次接收%d字节数据\r\n",U4_CB.RxOUT->e - U4_CB.RxOUT->s);                                  //打印WiFi本次接收的数据长度
			for(i=0;i<(U4_CB.RxOUT->e - U4_CB.RxOUT->s);i++)                                                              //循环输出接收的数据
				u1_printf("%02x ",U4_CB.RxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			if(SysCB.SysEventFlag&CONNECT_WIFI){                                                                          //已连接服务器，进入if分支
				Server_ProcessData(U4_CB.RxOUT->s,U4_CB.RxOUT->e - U4_CB.RxOUT->s);                                       //处理接收到的服务器数据
			}else{                                                                                                        //未连接服务器，进入else分支
				WiFi_ProcessData(U4_CB.RxOUT->s,U4_CB.RxOUT->e - U4_CB.RxOUT->s);                                         //处理接收到的WiFi模块数据
			}
			U4_CB.RxOUT ++;                                                                                               //串口4接收缓冲区OUT指针后移一项
			if(U4_CB.RxOUT == &U4_CB.se_RxBuff[RX_NUM-1])                                                                 //如果OUT指针到达接收缓冲区末尾，则需要回绕
				U4_CB.RxOUT = &U4_CB.se_RxBuff[0];                                                                        //串口4接收缓冲区OUT指针回绕到第0项
		}
		/*-----------------------------------------------------------------------------------------*/  
		/*                              串 口 4 发 送 数 据                              */
		/*-----------------------------------------------------------------------------------------*/
		if((U4_CB.TxOUT != U4_CB.TxIN)&&(U4_CB.TxCpltflag == 0)){                                                         //串口4发送缓冲 OUT指针 和 IN指针不等 且 发送空闲（DMA发送空闲），说明发送缓冲区有数据，且可以发送         		             					   						
		    u1_printf("WiFi模块本次发送%d字节数据\r\n",U4_CB.TxOUT->e - U4_CB.TxOUT->s + 1);                              //打印WiFi本次发送的数据长度
			for(i=0;i<(U4_CB.TxOUT->e - U4_CB.TxOUT->s + 1);i++)                                                          //循环输出发送的数据
				u1_printf("%02x ",U4_CB.TxOUT->s[i]);                                                                     //16进制输出
			u1_printf("\r\n\r\n");                                                                                        //输出2个回车换行
			if(HAL_UART_Transmit_DMA(&U4_CB.USART_Handler,U4_CB.TxOUT->s,U4_CB.TxOUT->e - U4_CB.TxOUT->s + 1)== HAL_OK){  //启动DMA发送，成功则进入if
				U4_CB.TxCpltflag |= TX_STA_DMA;                                                                           //标记DMA发送中
				U4_CB.TxOUT ++;                                                                                           //串口4发送缓冲区OUT指针后移一项
				if(U4_CB.TxOUT == &U4_CB.se_TxBuff[TX_NUM-1])                                                             //如果OUT指针到达发送缓冲区末尾，则需要回绕
					U4_CB.TxOUT = &U4_CB.se_TxBuff[0];                                                                    //串口4发送缓冲区OUT指针回绕到第0项
			}			
		}
		/*----------------------------------------------------------------------------------------*/
		/*                                LoRa 模 块 主 动 事 件                                */
		/*----------------------------------------------------------------------------------------*/	
		LoRa_ActiveEvent();                                                                                                                                    				
		/*----------------------------------------------------------------------------------------*/
		/*                                   LoRa 轮询逻辑                                         */
		/*----------------------------------------------------------------------------------------*/
		if(HAL_GetTick() - Poll_Timer >= 2000)
		{
			Poll_Timer = HAL_GetTick();
			LoRa_SendPoll(Poll_ID);
			Poll_ID++;
			if(Poll_ID > SUN_NUMBER) Poll_ID = 1;
		}		/*----------------------------------------------------------------------------------------*/
		/*                            WiFi模块 or 4G Cat1模块 主 动 事 件                         */
		/*----------------------------------------------------------------------------------------*/			
		WiFi_Cat1_ActiveEvent();                                                                                              
	}
}
