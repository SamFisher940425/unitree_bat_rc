# 开发环境与可重复编译

固定平台：ESP32-C3、ESP-IDF v5.5.6、C、FreeRTOS、4MB Flash。推荐Ubuntu 22.04或WSL2 Ubuntu。SDK、编译器和Python环境放在用户Home，仓库仅保存源码与配置。

## ESP-IDF环境

Ubuntu依赖（需要系统安装权限）：

```bash
sudo apt-get update
sudo apt-get install --no-install-recommends \
  git wget curl flex bison gperf python3 python3-pip python3-venv \
  cmake ninja-build ccache libffi-dev libssl-dev dfu-util libusb-1.0-0 \
  pkg-config make gcc g++ unzip xz-utils

mkdir -p "$HOME/esp"
git clone --branch v5.5.6 --recursive https://github.com/espressif/esp-idf.git \
  "$HOME/esp/esp-idf-v5.5.6"
cd "$HOME/esp/esp-idf-v5.5.6"
./install.sh esp32c3
```

官方安装与依赖说明见 [ESP-IDF v5.5.6](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32c3/get-started/index.html)。工具默认安装在`~/.espressif`，不向系统Python全局安装项目依赖。

回到本项目根目录：

```bash
./tools/with_idf.sh idf.py --version
./tools/with_idf.sh idf.py -C firmware set-target esp32c3
IDF_PY_BUILD_JOBS=8 ./tools/with_idf.sh idf.py -C firmware build
bash tools/run_checks.sh
```

`set-target`仅首次配置或切换目标时执行。包装脚本只改变子进程环境，核对SDK标签，并设置独立工具目录。若SDK不在默认位置，可设置`UNITREE_IDF_PATH`；若工具目录不同，可设置`UNITREE_IDF_TOOLS_PATH`。已有sdkconfig不会被sdkconfig.defaults静默覆盖，应核对生成配置。

## Windows烧录工具的隔离环境

如果使用WSL调用Windows COM的批量工具，可在Windows PowerShell准备独立Python环境（本机已有时不用重复安装）：

```powershell
py -3.12 -m venv "$env:USERPROFILE\.espressif\python_env\unitree_bat_rc_py312"
& "$env:USERPROFILE\.espressif\python_env\unitree_bat_rc_py312\Scripts\python.exe" -m pip install esptool==4.14.0
```

当前批量脚本固定使用0.2.6-dev校验包，四份镜像应位于`output/firmware/0.2.6-dev/`，校验清单为`firmware/releases/0.2.6-dev/manifest.json`。

在WSL项目目录验证：

```bash
bash tools/flash_baseline_wsl.sh --list-ports
bash tools/flash_baseline_wsl.sh COM5 --dry-run
```

默认通过Windows用户Home发现该环境。自定义环境时，`BAT_RC_WINDOWS_PYTHON`应指向Windows Python可执行文件在WSL中的路径。Windows程序互操作见 [微软说明](https://learn.microsoft.com/en-us/windows/wsl/filesystems#run-windows-tools-from-linux)。使用Windows COM无需USB透传。

两种硬件连接都适用，端口由电脑实际枚举决定：

| 产品数据接口 | Windows | Linux或已透传WSL |
| --- | --- | --- |
| H2原生USB / GPIO19 D+、GPIO18 D− | 原生USB对应的COM号 | 通常`/dev/ttyACM0` |
| H3 UART0 / 外接USB-UART适配器 | 适配器对应的COM号 | 通常`/dev/ttyUSB0` |

H2直连不需要外部USB-UART，也不需要为烧录切换业务固件的控制台配置。H2没有VBUS，独立供电、H6首次下载步骤和USB直连命令见 [README原生USB专节](../README.md#预留h2原生usb直连烧录)。

## 完全使用WSL Linux串口

按照 [微软USB透传说明](https://learn.microsoft.com/en-us/windows/wsl/connect-usb) 将选定设备挂入WSL。以下BUSID只是示例，必须按`usbipd list`的真实设备替换；不要共享无关设备。

Windows管理员PowerShell：

```powershell
usbipd list
usbipd bind --busid 2-6
usbipd attach --wsl --busid 2-6
```

保持WSL终端打开，在WSL查看节点：

```bash
ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```

UART适配器通常为`/dev/ttyUSB0`，原生USB通常为`/dev/ttyACM0`。权限不足时可由用户执行`sudo usermod -aG dialout "$USER"`并重新登录；不需要以root持续开发。设备被WSL占用期间Windows COM不可同时使用。拔插后可能需要重新attach；用完后在Windows执行`usbipd detach --busid 2-6`归还设备。

首次烧录的四段地址、H6和独立供电要求见 [README](../README.md#首次烧录)。仅`--dry-run`可以不进入下载模式；真正烧写前应确认当前产品和端口。
