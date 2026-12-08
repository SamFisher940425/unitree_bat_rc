# Unitree Battery Remote Controller

基于 ESP32-C3 的局域网电池按钮控制器：通过电磁铁触发干簧管，远程执行一次“短按 → 释放 → 长按”。目标平台为 **ESP-IDF v5.5.6、C、FreeRTOS、4MB Flash**。

当前软件版本 **0.2.6-dev**，采用 **100kΩ/100kΩ 分压、2.0倍电压还原、2.7V动作/OTA欠压门限**。软件构建和主机检查已通过；前序正式固件在开发板完成基本GPIO、AP配网及一轮正常OTA验证。定制产品板的供电、ADC精度、线圈温升、实际按键效果和异常回滚仍待实物验证。

## 功能与行为

- WPA2 SoftAP网页配网、静态IPv4、中文控制页和HTTP/JSON REST接口。
- 每机随机Token存入NVS，业务接口采用Bearer认证；网页仅在当前浏览器会话保存Token。
- 单次动作异步执行，忙时拒绝，不排队；近期request_id去重，重启后记录清空。
- 独立通电截止、累计预算、看门狗、ADC采样质量/新鲜度和欠压检查。
- 官方A/B OTA、完整镜像校验和启动自检确认；动作与升级互斥。
- Python标准库客户端，无自动重发控制请求。

`completed`只表示GPIO序列完成，不保证电池已经开机或关机。Type-C检测仅作状态参考，不触发动作或自动重试。第一版面向可信局域网，使用HTTP，无TLS、BLE、MQTT或云服务。

## 硬件配置

| 功能 | GPIO | 说明 |
| --- | --- | --- |
| COIL_EN | 3 | 高有效，驱动Q2开断5V模块负极，默认低 |
| BAT_ADC | 0 / ADC1_CH0 | R4=100kΩ、R8=100kΩ、C2=100nF，系数2.0 |
| CHR_DET | 1 | 修正Q1电路，低有效，200ms消抖 |
| CFG_KEY | 10 | 低有效，长按3秒开启配网 |
| UART0 | RX=20 / TX=21 | 3.3V逻辑 |
| 原生USB | D−=18 / D+=19 | USB Serial/JTAG |
| BOOT | 9 | H6短接接地进入下载，正常运行断开 |

GPIO编号不是模组焊盘编号。当前本地12-08图纸已采用100kΩ/100kΩ，并新增Q2切断XR2981供电负极；模块EN上拉恢复、输入输出负极内部共地由用户确认。Q2选型、浮动模块地及低压工作范围仍有待处理项，见 [本次硬件评审](docs/Hardware_Review_2026-12-08.md) 和 [硬件规格](docs/Hardware_Spec.md)。

ADC每秒进行16次oneshot采样，逐次官方校准后取平均，至少8次成功才有效。采样和换算电压不做软件限幅；满量程提示仅说明测量质量，不增加控制禁止条件。当前档位有效测量范围约0–2.5V，满电4.2V分压后为2.1V。

## 编译

环境准备见 [Environment_Setup.md](docs/Environment_Setup.md)。SDK和Python工具安装在用户Home，保持在仓库之外。

```bash
git clone https://github.com/SamFisher940425/unitree_bat_rc.git
cd unitree_bat_rc

# 仅首次配置目标时需要
./tools/with_idf.sh idf.py -C firmware set-target esp32c3

IDF_PY_BUILD_JOBS=8 ./tools/with_idf.sh idf.py -C firmware build
```

应用镜像为 `firmware/build/unitree_bat_rc.bin`。首次烧录还需要同目录生成的bootloader、分区表和初始otadata；网页OTA只上传应用bin。

`with_idf.sh`只为子进程加载固定SDK环境。限制并发使用`IDF_PY_BUILD_JOBS`，不向idf.py传全局`-j`。

## 首次烧录

新板步骤：**真正断电 → 短接H6 → 独立供电进入ROM下载 → 连接数据接口并烧录 → 断电、移除H6 → 再上电**。

- UART：适配器须3.3V逻辑；GND→H3.1，TXD→H3.2，RXD→H3.3。
- 原生USB：GND→H2.1，D+→H2.2，D−→H2.3，无需外部USB-UART。
- H2没有VBUS，H3也没有供电脚，产品需从自身电源路径供电。断电复位时应确认3.3V真正掉下，必要时断开外部信号排除回灌。

### 预留H2：原生USB直连烧录

H2连接ESP32-C3内部的USB Serial/JTAG控制器，电脑USB数据线可直接接到它，不需要CP2102等USB-UART适配器。它在Windows仍显示为`COMx`，在Linux通常是`/dev/ttyACM0`；因此烧录命令使用COM参数也可以是在走原生USB。依据见 [乐鑫原生USB说明](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/api-guides/usb-serial-jtag-console.html)。

| 电脑USB信号 | 产品接线 |
| --- | --- |
| GND | H2.1 / GND |
| D+ | H2.2 / GPIO19 |
| D− | H2.3 / GPIO18 |
| VBUS / 5V | 不接H2；H2.4为NC，留空 |

H2没有供电脚，产品仍需从自身电源路径独立供电；这里使用的是H2数据排针，充电模块的Type-C接口不承担固件下载。

1. 确认产品真正断电，短接H6，使GPIO9接地。
2. 给产品独立供电进入ROM下载，再接上述USB数据线。
3. Windows查看设备管理器或列出端口，选择本次H2连接新出现的COM号；不用沿用USB-UART适配器的COM号。Linux选择实际`/dev/ttyACM*`。
4. 写入完整初始镜像。成功后断开USB数据线和产品电源、移除H6，再上电正常运行。

**WSL调用Windows工具，无需USB透传：**以下使用本地0.2.6-dev封存包，包的放置及校验规则见下方说明。`COM7`仅作原生USB端口示例，请按实际值替换。

```bash
bash tools/flash_baseline_wsl.sh --list-ports
BAT_RC_USB_COM=COM7
bash tools/flash_baseline_wsl.sh "$BAT_RC_USB_COM" --dry-run
bash tools/flash_baseline_wsl.sh "$BAT_RC_USB_COM"
```

**Linux或已USB透传的WSL：**将下方完整烧录命令中的`BAT_RC_PORT`设为实际原生USB节点，例如`/dev/ttyACM0`，四段镜像及地址相同。该命令使用自行编译的镜像。

USB硬件支持自动进入下载模式；本项目封存烧录脚本使用`--before no_reset --after no_reset`，仍按上述人工H6/断电流程操作。换板后应重新确认端口。正式产品板USB数据通路尚待实物验证，本说明没有把方法核对当作实际烧录通过。

### Linux / WSL完整烧录命令（H2 USB与H3 UART通用）

WSL使用Linux串口前，需要按 [微软USB透传说明](https://learn.microsoft.com/en-us/windows/wsl/connect-usb) 把设备挂接到WSL。Windows的COM5不是Linux的设备路径；透传后用实际的`/dev/ttyUSB*`或`/dev/ttyACM*`。

```bash
BAT_RC_PORT=/dev/ttyACM0  # H2原生USB；H3的USB-UART通常改为/dev/ttyUSB0，以实际枚举为准

./tools/with_idf.sh python -m esptool --chip esp32c3 --port "$BAT_RC_PORT" --baud 460800 \
  --before no_reset --after no_reset write_flash \
  --flash_mode dio --flash_size 4MB --flash_freq 80m \
  0x0 firmware/build/bootloader/bootloader.bin \
  0x8000 firmware/build/partition_table/partition-table.bin \
  0xd000 firmware/build/ota_data_initial.bin \
  0x10000 firmware/build/unitree_bat_rc.bin
```

`no_reset`对应人工H6/电源操作。成功条件为命令退出0且写入通过哈希校验；传输不稳时可把波特率改为115200。

### WSL调用Windows工具（H2 USB与H3 UART通用，免USB透传）

WSL可以直接调用Windows的Python/esptool，设备仍由Windows管理。H2原生USB与H3 USB-UART都使用各自实际枚举的COM号，脚本对两种连接均适用；下例COM5仅为示例。准备Windows隔离环境和自定义路径的方法见 [环境说明](docs/Environment_Setup.md)。

固定版本批量工具：

```bash
bash tools/flash_baseline_wsl.sh --list-ports
bash tools/flash_baseline_wsl.sh COM5 --dry-run
bash tools/flash_baseline_wsl.sh COM5
```

脚本自动查找Windows用户Home下的`.espressif/python_env/unitree_bat_rc_py312`，也可用`BAT_RC_WINDOWS_PYTHON`指定其WSL路径。它固定校验0.2.6-dev封存包的四份镜像、地址、大小、SHA256与工具版本；`--dry-run`不打开串口。

**封存包的二进制不包含在源码Git中。** 若维护者提供相应包，将文件放在`output/firmware/0.2.6-dev/`；校验依据为 [公开清单](firmware/releases/0.2.6-dev/manifest.json)。自行编译产生的镜像请用上节四段命令烧录，不能用不同构建替换封存包而继续沿用旧哈希。

```bash
BAT_RC_FLASH_BAUD=115200 bash tools/flash_baseline_wsl.sh COM5
```

批量UART可以让适配器留在电脑上，逐块更换产品端接线并执行一次命令；原生USB换板后COM号可能改变。完整初始包会重置otadata并选择ota_0，仅用于新板首次制作；已有设备日常升级使用OTA。NVS不在该四段写入范围内，返工旧板可能保留网络和Token。新板启动后按每机流程生成独立Token并配网。

## 配网与使用

1. 无已保存网络时出现`Unitree-Bat-RC-XXXX`热点。默认配网页面为`http://192.168.4.1/provision`。
2. 热点名称取AP MAC末4位；接入密码为`UBRC-`加AP BSSID末6位大写十六进制。STA MAC与AP MAC需区分，详见 [配网说明](docs/Provisioning.md)。
3. 长按GPIO10配网键3秒，开启约10分钟物理授权，查看并保存每机Token。
4. 填写2.4GHz Wi-Fi、密码、静态IP、掩码、网关、DNS和设备名称；验证成功才保存并关闭热点，失败保留旧配置。
5. 回到局域网访问`http://<设备IP>/control`，输入Token。自检就绪、采样有效且电压允许时执行一次动作。
6. `/update`上传本项目应用bin。上传中断或结果不明时先查询，不自动重传。重启后通过启动自检才标记新镜像有效。

Token和Wi-Fi密码不得写进代码、提交记录或普通日志。配网页面修改Token前需要物理授权；查看Token不等同于重新生成。

## REST与客户端

API定义见 [API_Reference.md](docs/API_Reference.md)。在本机隐藏输入Token，再通过环境变量交给客户端，避免将Token写入命令行参数或历史。

```bash
read -r -s -p 'Token: ' BAT_RC_TOKEN
echo
export BAT_RC_TOKEN
python3 tools/api_client.py --url http://192.168.1.50 info
python3 tools/api_client.py --url http://192.168.1.50 status
unset BAT_RC_TOKEN
```

默认动作500/500/3000ms，长按可设置100–5000ms；单段独立通电截止5500ms、累计7000ms、序列13000ms。动作/OTA系统电压最低2.7V。软件欠压仅禁止动作和升级，不切断持续3.3V电源；这些参数的电气与温升裕量仍需实物验证。 已保存的NVS时序在升级后继续保留；要将旧设备改成新默认值，请在控制页保存500/500/3000ms。封存烧录脚本现固定写入0.2.6-dev；首次烧录会写初始otadata，但不清除已有NVS。已有设备日常升级仍使用网页OTA应用bin。

## 检查与验证状态

```bash
bash tools/run_checks.sh
```

该脚本执行固定SDK构建、ASan/UBSan动作模型/OTA前缀/双栈地址检查、Python客户端及烧录假后端测试、原始硬件文件哈希和产物配置检查，不连接真实设备。新生成的报告位于被忽略的`docs/validation/`。

前序开发板已验证基本GPIO输入/输出、AP网页配网、静态STA、认证及一轮正常OTA；12-08的NMOS功率回路与100kΩ/100kΩ正式产品板尚待电气验收。坏镜像、断电和启动失败回滚、多轮A/B、负载波形/温升等场景仍列在 [Test_Plan.md](docs/Test_Plan.md)。编译成功不代表上述实体场景通过。

## 仓库结构

| 路径 | 内容 |
| --- | --- |
| `firmware/main/` | GPIO/ADC、动作控制、NVS、网络、HTTP、OTA和启动自检 |
| `firmware/web/` | 嵌入式中文网页 |
| `firmware/releases/` | 封存版本的公开校验清单，不含二进制 |
| `hardware/` | 项目原理图、两份网表及原件哈希；第三方下载资料不分发 |
| `tools/` | SDK环境包装、检查、REST客户端和首次烧录工具 |
| `tests/` | 无设备主机测试 |
| `docs/` | 硬件、需求、环境、API、配网和测试说明 |

构建目录、SDK/Python环境、凭据、Flash/NVS转储、本机日志及下载的第三方资料由`.gitignore`排除。第三方资料通过文档链接获取。

## 许可证

本仓库作者原创内容采用 **GNU GPL v3.0 only（GPL-3.0-only）**，完整条款见 [LICENSE](LICENSE)。第三方依赖和资料保留原有版权及许可证，见 [NOTICE](NOTICE)。
