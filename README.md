# 基于CH32H417的EdgeAI无创血糖检测与心血管异常诊断系统

本仓库整理了一个基于沁恒 CH32H417 RISC-V MCU 的端侧 EdgeAI 健康监测原型系统。项目融合 PPG 光学信号、皮肤温度、环境温湿度与心血管特征，在 MCU 本地完成无创血糖趋势预测、心血管异常状态识别、LVGL 可视化显示与结果提示。

> 说明：本项目定位为嵌入式竞赛作品和健康监测原型，不作为医疗诊断依据。

## 项目特点

- CH32H417 双核 RISC-V MCU 工程，包含 V3F/V5F 双核工程入口。
- MAX30102、GY906、SI7021、AD8232 等多传感器采集与特征处理。
- Edge Impulse / TensorFlow Lite Micro 异常状态识别模型。
- 轻量 MLP 血糖趋势预测模型及参数包部署。
- LVGL 本地图形界面，支持检测流程引导、指标显示和状态提示。
- 离线端侧推理，不依赖云端完成核心检测流程。

## 目录结构

```text
技术文档/                                           技术文档 PDF
演示视频/                                           项目演示视频
重要代码/EdgeGlu_Check_嵌入式设计大赛/
  EdgeGlu Check嵌入式大赛/
    CH32H417QEU_嵌赛.wvsln                          MounRiver Studio 解决方案
    Common/                                         公共驱动、LVGL 移植、UI
    V3F/                                            CH32H417 V3F 核工程
    V5F/                                            CH32H417 V5F 核工程和主业务逻辑
    ThirdParty/LVGL/lvgl/                           LVGL 源码
```

## 核心源码位置

- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/V5F/User/main.c`
- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/V5F/Driver/`
- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/V5F/User/glucose_infer.cpp`
- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/V5F/User/ai_infer.cpp`
- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/V5F/User/ei_model_wrapper.cpp`
- `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/Common/ui/`

## 开发环境

- IDE：MounRiver Studio
- MCU：CH32H417QEU
- Toolchain：WCH RISC-V GCC / OpenOCD
- UI：LVGL
- AI：Edge Impulse SDK / TensorFlow Lite Micro，自定义轻量 MLP 参数包

## 编译与运行

1. 安装 MounRiver Studio，并确认 CH32H417 支持包和 RISC-V 工具链可用。
2. 打开 `重要代码/EdgeGlu_Check_嵌入式设计大赛/EdgeGlu Check嵌入式大赛/CH32H417QEU_嵌赛.wvsln`。
3. 根据需要分别导入或构建 `V3F` 与 `V5F` 工程。
4. 使用 WCH-Link 或兼容调试器烧录到 CH32H417QEU 开发板/自研 PCB。
5. 如需启用 OneNET/ESP8266 上传功能，请在 `V5F/User/onenet.h` 中填入自己的 Wi-Fi 和 OneNET 鉴权信息。

## 开源前脱敏

仓库中的 OneNET 和 Wi-Fi 配置已替换为占位符：

```c
#define WIFI_SSID         "YOUR_WIFI_SSID"
#define WIFI_PASS         "YOUR_WIFI_PASSWORD"
#define ONENET_DEV_ID     "YOUR_ONENET_DEVICE_ID"
#define ONENET_PRO_ID     "YOUR_ONENET_PRODUCT_ID"
#define ONENET_AUTH_INFO  "YOUR_ONENET_AUTH_INFO"
```

请不要把真实 Wi-Fi 密码、OneNET 鉴权串、设备密钥或个人路径提交到公开仓库。

## 第三方组件

本项目包含 LVGL、Edge Impulse SDK、TensorFlow Lite Micro、WCH CH32H417 外设库等第三方组件。相关许可证见各自目录中的 LICENSE/LICENCE 文件，汇总见 `NOTICE.md`。

## 医疗免责声明

本项目仅用于嵌入式系统学习、竞赛展示和健康监测原型验证。无创血糖预测与心血管异常识别结果不应作为医疗诊断、治疗或用药依据。任何医疗相关决策应咨询专业医疗人员。

