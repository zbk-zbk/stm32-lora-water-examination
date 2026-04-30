# 基于 LoRa 的分布式水质监测系统

本仓库是一个基于 STM32 和 LoRa 的分布式水质监测系统设计，包含水质采集节点、LoRa 网关程序以及配套硬件资料。系统面向多点水质监测场景：多个节点采集水温、pH、TDS、浊度等数据，通过 LoRa 自定义数据帧发送到网关；网关汇总并解析节点数据后，通过 WiFi 或 4G Cat.1 接入 OneNET 云平台，实现远程数据查看、节点在线状态管理、阈值下发和外设控制。

## 项目特点

- 分布式 LoRa 组网：网关按节点 ID 轮询，节点按需回传当前水质数据。
- 多参数水质采集：支持温度、pH、TDS、浊度四类指标。
- 本地显示与报警：节点端通过 OLED 显示实时数据，超过阈值时驱动蜂鸣器报警。
- 云平台接入：网关使用 MQTT 接入 OneNET，支持子设备上线/离线和属性上报。
- 双链路联网：网关优先使用 WiFi 接入，异常或超时后可切换到 4G Cat.1。
- 远程控制：云端可下发节点阈值，也可控制节点外设开关状态。
- 硬件资料完整：仓库包含原理图、PCB PDF 和 Gerber 文件，便于复现和修改。

## 系统架构

![系统总体架构](docs/系统总体架构.png)

节点负责传感器采样、数据显示和本地报警；网关负责 LoRa 轮询、数据解析、MQTT 上报和云端命令转发。当前网关程序默认配置 3 个子设备，设备名为 `D001`、`D002`、`D003`。

项目补充图如下：

<img width="865" height="645" alt="system-architecture" src="https://github.com/user-attachments/assets/5333c18a-2134-4cdf-b5ce-f892feb6fd96" />

<img width="865" height="568" alt="gateway-node-flow" src="https://github.com/user-attachments/assets/72d98a62-acd0-4ce6-8788-9992a6043505" />

<img width="865" height="1026" alt="application-display" src="https://github.com/user-attachments/assets/5237718f-44b9-4830-ae6d-e8d50a998c53" />

## 目录结构

```text
.
├── TEST2-STM32GE41 -rtos-节点-V8/   # 水质采集节点程序，STM32G4 + FreeRTOS
│   ├── Core/Inc/                    # 用户头文件
│   ├── Core/Src/                    # 用户源文件
│   ├── Drivers/                     # STM32G4 HAL/CMSIS 驱动
│   ├── Middlewares/Third_Party/     # FreeRTOS 中间件
│   └── MDK-ARM/                     # Keil MDK 工程文件
├── 网关V8/                           # LoRa 网关程序，STM32G0
│   ├── USER/                        # 网关主逻辑、LoRa、WiFi/Cat.1、MQTT
│   ├── HARDWARE/                    # 外设驱动封装
│   ├── HMAC/                        # OneNET token/HMAC 相关代码
│   └── STM32G0xx_HAL_Driver/        # STM32G0 HAL 驱动
├── 硬件/                             # 原理图、PCB、Gerber 文件
│   ├── V1/
│   └── V2/
├── .gitignore
└── readme.md
```

## 节点程序

节点工程位于 `TEST2-STM32GE41 -rtos-节点-V8`，主要基于 STM32G4、HAL 库和 FreeRTOS 实现。

核心任务：

- `init_task`：初始化 OLED、LoRa 和传感器。
- `sensor_task`：周期采集温度、pH、TDS、浊度，并根据阈值控制蜂鸣器。
- `oled_display_task`：刷新 OLED 显示。
- `lora_rx_task`：轮询接收网关下发的 LoRa 帧，收到轮询帧后回传数据。

主要传感器与数据处理：

- 温度：DS18B20。
- pH：ADC 电压换算，限制到 0-14。
- TDS：ADC 电压换算，并进行温度补偿，限制到 0-1000 ppm。
- 浊度：ADC 电压换算，并进行温度补偿，限制到 0-1000。

默认报警阈值：

| 参数 | 默认阈值 |
| --- | ---: |
| 温度 | 40.0 |
| pH | 10.0 |
| TDS | 500.0 |
| 浊度 | 800.0 |

## 网关程序

网关工程位于 `网关V8`，主要基于 STM32G0、HAL 库、LoRa 模块、WiFi 模块和 4G Cat.1 模块实现。

核心功能：

- 初始化 LoRa、WiFi、Cat.1、MQTT、定时器和串口 DMA。
- 每 2 秒轮询一个节点，节点 ID 在 1-3 之间循环。
- 解析节点上传的水质数据帧，并生成 OneNET 物模型 JSON。
- 通过 MQTT 发布子设备上线、离线和属性上报消息。
- 解析云端下发的属性控制命令，将开关命令或阈值命令转发给对应节点。
- 维护节点在线状态，超过 15 秒未收到数据则上报离线。

联网逻辑：

- WiFi 使用 Airkiss 配网并连接 MQTT 服务器。
- 若 WiFi 连接超时，可切换到 4G Cat.1 连接。
- MQTT 心跳周期约 15 秒，心跳异常时触发系统复位重连。

## LoRa 通信协议

本项目使用 LoRa 定点传输，网关和节点之间在模块地址头之后定义应用层数据帧。

### 节点数据上报

节点上报帧格式：

```text
[AddrH][AddrL][Channel]
[0xFF][0xFE][DeviceID]
[TDS(float)][Turbidity(float)][Temperature(float)][pH(float)]
[pH阈值(float)][温度阈值(float)][TDS阈值(float)][浊度阈值(float)]
[0xFD][0xFC]
```

其中 `AddrH AddrL Channel` 是 LoRa 模块定点传输头，当前节点发送到网关时使用 `00 02 17`。网关从应用层帧头 `FF FE` 开始解析，解析后上报到 OneNET。

### 网关轮询节点

网关轮询帧格式：

```text
[0xFF][DeviceID][0x01][0xFE]
```

节点收到与自身 ID 匹配的轮询帧后，立即打包并发送当前水质数据。

### 阈值下发

网关向节点下发单个阈值：

```text
[0xFF][DeviceID][ThresholdType][Value(float)][0xFE]
```

`ThresholdType` 定义：

| 类型 | 含义 |
| --- | --- |
| `0x01` | 温度阈值 |
| `0x02` | pH 阈值 |
| `0x03` | TDS 阈值 |
| `0x04` | 浊度阈值 |

## OneNET 物模型

网关通过 OneNET MQTT 主题进行子设备管理和属性上报。

常用主题：

```text
$sys/{GW_PRODUCTID}/{GW_DEVICENAME}/thing/sub/login
$sys/{GW_PRODUCTID}/{GW_DEVICENAME}/thing/sub/logout
$sys/{GW_PRODUCTID}/{GW_DEVICENAME}/thing/pack/post
```

上报属性包括：

- `tds`
- `turbidity`
- `temperuature`
- `ph`
- `ph_Threshold`
- `temp_Threshold`
- `tds_Threshold`
- `TU_Threshold`

可下发控制属性包括：

- `ph_Threshold`
- `temp_Threshold`
- `tds_Threshold`
- `TU_Threshold`

注意：工程中的产品 ID、设备名、密钥等配置位于网关 `USER/main.h`。公开仓库或复用本项目时，建议替换为自己的 OneNET 产品信息，并避免提交真实设备密钥。

## 开发环境

推荐环境：

- Keil MDK-ARM 5
- STM32CubeMX / STM32CubeIDE，用于查看或调整外设配置
- ST-Link 或 J-Link 下载调试器
- OneNET 物联网平台账号
- 支持 AT 指令的 WiFi 模块和 4G Cat.1 模块
- LoRa 定点传输模块

工程入口：

- 节点：`TEST2-STM32GE41 -rtos-节点-V8/MDK-ARM/TEST2-STM32GE41.uvprojx`
- 网关：`网关V8/USER/工程文件.uvprojx`

## 使用说明

1. 打开节点工程，确认 `Core/Inc/lora.h` 中的节点 ID、LoRa 地址和信道配置。
2. 打开网关工程，确认 `USER/main.h` 中的子设备数量、OneNET 产品信息和设备名。
3. 分别编译并下载节点程序和网关程序。
4. 确认 LoRa 模块地址、信道、串口波特率等参数一致。
5. 给网关配置 WiFi，或插入可用的 4G Cat.1 网络环境。
6. 在 OneNET 平台创建对应产品、网关设备和子设备物模型。
7. 上电后观察网关串口日志、OneNET 子设备在线状态和属性数据。

## 硬件资料

硬件资料位于 `硬件` 目录，包含 V1、V2 两版设计文件：

- 原理图 PDF
- PCB PDF
- Gerber 生产文件

可根据实际传感器接口、供电方式和外壳尺寸继续修改。

## 说明

本项目为毕业设计/课程设计性质的嵌入式物联网项目，代码中保留了调试日志、实验性兼容逻辑和部分历史接口。若用于实际部署，建议进一步完善密钥管理、异常恢复、传感器标定、数据校验和低功耗策略。
