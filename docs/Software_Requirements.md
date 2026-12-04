# 软件需求与实现范围

记录日期：2026-12-04。当前0.2.5-dev采用100kΩ/100kΩ分压、系数2.0；电压保护仅做欠压，动作和OTA门限统一2.7V。当前交付状态见 [README](../README.md)。前序正式固件在开发板完成基本接口验证，定制PCB与功率电路尚待实物。

## 平台与边界

ESP-IDF v5.5.6、C、FreeRTOS，目标 ESP32-C3、4MB Flash、160MHz，使用官方 GPIO、ADC、Wi-Fi、HTTP、NVS、OTA API。SDK 位于用户 Home，隔离工具/Python 在 ~/.espressif。固件按 board、controller/control_model、store、network、web_server、ota/ota_policy 和启动程序划分；原生中文 HTML/CSS/JS 内嵌，不依赖 CDN 或大型前端框架。

第一版仅可信局域网 HTTP/JSON、静态IPv4、SoftAP配网。无 BLE、MQTT、mDNS、云端、TLS、账户体系、Secure Boot、签名升级或 Flash Encryption；不实现绝对开/关机接口或开关机闭环。

## 动作与保护

- ACT-01：一个有效新 trigger 只执行一次短按—释放—长按。默认500/500/2000ms；completed 仅代表 GPIO 序列完成，不保证宇树电池开关状态。
- ACT-02：三个时间由 API 完整校验后一次保存 NVS；受理动作时复制时序快照，动作中不改写。API 不开放任意 GPIO 常亮，不允许放宽独立保护限制。
- ACT-03：独立 FreeRTOS 任务异步执行，HTTP受理返回202。一次仅一个活跃动作；忙拒绝新请求，不设置等待队列。任何过度调度迟到、过期/无效 ADC、低压或安全截止均使动作失败并关闭输出。
- ACT-04：初始 GPIO 先预装低电平再设输出。正常结束、异常和关机回调关闭线圈，复位不恢复动作；板级100kΩ下拉提供复位时默认关闭。实际线圈释放过程是续流退磁，须实体测量。
- ACT-05：通电由 esp_timer ISR 独立截止，GPIO 控制路径放 IRAM；按已用实际累计时间计算下一段剩余预算，截止故障锁定至重启。动作任务订阅任务看门狗，构建启用超时 panic；这仍是 MCU 软件保护，不是已验证的外部硬件保护。
- ACT-06：网络断开不重复动作，不影响已经受理序列按安全限制结束。Type-C/VBUS 只更新显示，永不触发、补做或重试动作。
- ACT-07：按 request_id 保留32条 RAM 动作记录，环形淘汰终态；重复ID先查询原记录，不再次驱动。重启/掉电丢失记录，淘汰后不能识别旧ID。客户端不得自动重发结果不明的请求，404不证明历史未执行。

状态 accepted → short_press → release → long_press → completed；异常进入 failed。无活跃动作时状态接口 operation_state=idle，最近终态保留在 last_operation。时序和每次动作的 uptime 毫秒值均与当次启动相关。

## 采样与实验参数

GPIO 和电路参数集中在 [board_config.h](../firmware/main/board_config.h)，实验限制集中在 [app_limits.h](../firmware/main/app_limits.h)。

| 参数 | 当前实现初值 | 验证状态 |
| --- | --- | --- |
| 短按 / 释放 / 长按默认值 | 500 / 500 / 2000ms | 待实体电池实验 |
| 短按范围 | 50–1500ms | 软件边界主机检查通过；热/电气待验证 |
| 释放范围 | 50–5000ms | 退磁与干簧管释放待测 |
| 长按范围 | 100–2800ms | 实体效果待测 |
| 独立连续 / 累计通电 | 3000 / 3500ms | ISR逻辑已编译，真实截止电流/波形待测 |
| 整个序列 / 步骤迟到 | 10000 / 200ms | 纯C模型边界已检查，实体调度抖动待测 |
| 动作 / OTA最低电压 | 2700 / 2700mV | 0.2.4-dev按用户要求统一；供电压降/稳压与写Flash裕量待实物验证 |
| ADC | 每1秒16次采样，至少8次有效；逐次官方校准后取均值，100kΩ/100kΩ还原系数2.0 | 无校准不猜电压；实测误差预算待定 |
| ADC采样有效性 / 过期 | 不设电压有效范围；至少8次读取且校准成功，样本≤5000ms、监控心跳≤1秒 | 电压保护仅欠压；不做软件电压钳位或高端饱和/过压拒绝；硬件饱和不等于准确电压 |
| VBUS消抖 / 监控任务 | 200ms / 20ms循环 | 按修正电路低有效，电平裕量/插拔待测 |
| 配网按键 / AP超时 | 3秒 / 10分钟 | 开发板基本配网已验证；定制板及超时边界待测 |
| 网页状态刷新 | 1秒 | 仅GET轮询，不自动重发控制 |
| 电源管理 | 固定160MHz、Wi-Fi省电关闭、禁用PM/睡眠 | 构建/代码已核对，耗电待测 |

bat_adc 采样的是 H1 后系统电源，不等同于充电状态或裸电芯开路电压。usb_vbus_present 为经消抖的设计推断；无有效读数/监控过期时 null，target_power_estimate=unknown。有效时仅 likely_on/likely_off，不构成控制闭环。coil_active 是 GPIO 命令，无线圈电流反馈。

ADC数值不做软件限幅；原始满量程计数和提示仅说明测量质量，不拒绝控制。超量程的校准/分压换算值不能当作真实输入电压。2.7V是用户指定的软件许可门限，不是通用的电芯0%电量标定；当前固件欠压禁止动作/OTA，但没有切断持续3.3V电源的硬件控制能力。

采集链为ESP-IDF C API adc_oneshot_read → adc_cali_raw_to_voltage → 批次均值，不使用MicroPython。MicroPython ESP32端的read与read_u16使用同一采样helper，read_u16仅扩展返回数值范围，不额外滤波、不增加ADC有效位数；本项目保留已有16次均值与正式板C2低通，不为该说法切换框架。依据：[MicroPython ADC API](https://docs.micropython.org/en/latest/library/machine.ADC.html)、[ESP32端实现](https://github.com/micropython/micropython/blob/master/ports/esp32/machine_adc.c)。

## 配网与保存

- NET-01：无保存配置时 WPA2 SoftAP 与 STA 接口并存（支持扫描，STA 不自动连接）。SSID为 Unitree-Bat-RC-XXXX；AP密码采用公开的 BSSID 派生规则，具体见 [Provisioning.md](Provisioning.md)。默认192.168.4.1，AP/24与候选STA子网冲突时换非重叠地址。
- NET-02：扫描2.4GHz网络；SSID/设备名称各最多32字节；支持开放网络、8–63字节密码或64位十六进制PSK。验证四段IPv4、连续掩码、主机地址/网关关系和DNS，拒绝非法值。
- NET-03：候选配置复制到RAM，在维护互斥区最多验证30秒；当前SSID、静态IP匹配并收到 GOT_IP 后才写NVS。失败保留并恢复原配置。此验证不检测地址冲突，不保证网关、DNS或外网可达。
- NET-04：保存成功关闭AP。平常使用静态STA，掉线按1–30秒退避重连，不清配置、不产生动作。
- NET-05：长按3秒开启/续期物理配网会话，超10分钟撤销Token敏感权限；有保存配置时关闭AP，无配置时保持AP可恢复。动作/OTA/其他维护忙时忽略本次物理切换，用户需稍后重新长按；不排队操作线圈。
- NET-06：首次自动AP允许填写网络，查看或重置Token仍需实体长按并从AP本地地址访问。AP页面和接口不在STA地址开放；网络写入、扫描、Token变化均与动作/OTA互斥。
- NET-07：时序、网络采用版本化NVS结构，Token独立保存；重启/OTA保留。NVS初始化、长度/版本/内容检查失败时不自动擦除，也不以默认值静默覆盖损坏数据。

## 认证、HTTP、网页和客户端

- API-01：/api/v1 下已注册接口均使用每机32随机字节生成的64位十六进制Token，Bearer认证。首次生成在Wi-Fi/RF启动之后使用官方随机源；不以MAC充当业务Token。
- API-02：info、status、trigger、operations/{id}、operations?request_id、config、reboot、ota 的实际字段/错误见 [API_Reference.md](API_Reference.md)。JSON限制长度，拒绝重复键、未知字段、非整数和非法范围。
- API-03：动作受理、维护互斥和近期动作去重由同一控制锁保护。配置/重启/OTA等写操作的ID用于关联，不自动继承trigger去重保证。
- API-04：Token和Wi-Fi密码不进源码、普通日志、错误回显或Git。Token只在物理AP会话显式查看/重置时回传；业务GET不返回原始凭据。网页仅sessionStorage保存Token。
- UI-01：/control显示状态/电压/VBUS推测、单次动作、时序配置、结果和重启；/update上传应用bin；AP根路径和/provision提供配网、扫描和Token管理。无直接GPIO绕过入口。
- UI-02：动作POST前保存pending请求ID。响应未知时仅GET追踪，404后仍需人工确认才能清除待确认标记；不自动补发。错误恢复、Wi-Fi重连、浏览器轮询都不得触发动作。
- CLIENT-01：[Python标准库客户端](../tools/api_client.py)无自动重试、不跟随重定向，写请求发送前显示ID。失联/不可解析写响应标为UnknownOutcome；命令行和curl示例不得含自动重试。

## OTA与启动

- OTA-01：官方A/B两个应用槽和otadata，无factory，4KiB缓冲写非运行槽；Flash4MB，应用槽各1984KiB。官方分区工具及真实构建产物容量检查通过。
- OTA-02：只接受带附加SHA-256的本项目ESP32-C3应用bin。先验证前缀/容量，再写入；完整接收后使用官方镜像校验并核对精确长度，成功才选择下次启动槽。拒绝错误项目/芯片、bootloader、合并镜像、截断、损坏及尾随数据。
- OTA-03：动作与OTA全程互斥；上传中保持关闭，持续检查电压/ADC/核心心跳。接收中断、超时、写入或校验失败不选择新启动槽，abort并释放互斥；成功后保持互斥到重启。不是根据VBUS判断是否允许升级。
- OTA-04：新镜像pending_verify时不开放动作，软件自检至少10秒、连续3秒健康后才调用官方标记有效。关键初始化失败或15秒内未通过则请求官方回滚；确认前异常复位由引导程序回滚。无可用旧镜像/回滚失败则保持输出关闭和不就绪，需人工恢复。
- OTA-05：软件自检要求ADC校准/采样有效、板级/动作任务心跳、输出关闭、网络模块初始化；不要求STA已经连接，也不把低电量本身当作坏固件。非pending启动在暂时不健康时保留已启动的网络/HTTP服务并等待恢复。
- OTA-06：NVS配置与Token保留，历史动作不恢复。当前版本不自动迁移未知NVS结构，遇到不兼容版本安全失败；未来格式变更需单独实现迁移并测试回滚兼容。
- OTA-07：代码编译与镜像离线检查已完成；前序开发板已验证一轮正常OTA槽位切换和启动确认。断电保持、多轮A/B、启动失败回滚及定制产品板仍须实体验证。

## 阶段与交付状态

环境、驱动、动作、网络、HTTP/网页/客户端、OTA/自检的软件实现与编译已完成；开发板基本GPIO、配网、认证和一轮正常OTA已验证。定制产品板联调、故障注入、耗电/温升、实际电池按键效果与参数定稿仍待执行，见 [测试计划](Test_Plan.md)。

改动须通过构建和相应检查，再更新公开说明与测试结论。构建、设备原始日志及含本机信息的交接记录保留在本地；Token、Wi-Fi密码、Flash/NVS转储不进入Git。烧录、擦除、eFuse和USB透传属于设备操作，应由操作者明确选择目标后执行。公开发布仅包含作者原创工程内容及许可证允许分发的内容。
