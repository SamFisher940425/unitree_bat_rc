# 配网与凭据

当前实现面向可信局域网，已在开发板验证AP配网、静态STA、认证及一轮正常OTA；定制PCB和断电/故障情景仍待测。第一版采用静态IPv4，不使用BLE或mDNS。

- 无已保存网络时启动WPA2 SoftAP，SSID为Unitree-Bat-RC-XXXX，XXXX是AP接口MAC末4位大写十六进制。
- 简单配网密码按公开规则由AP的BSSID生成：`UBRC-`加末6位大写十六进制（无冒号）。这是方便初次接入的公开规则，不是独立安全凭据；实际设备值不在源码、普通日志或Git中保存。BSSID可在Windows `netsh wlan show networks mode=bssid`或无线扫描工具中读取。每机API Token仍为独立32字节随机数，二者用途不同。
- MAC来源必须区分：串口烧录工具和路由器通常显示STA/基准MAC，热点扫描得到的BSSID属于AP接口。当前SDK配置分配4个通用MAC，AP在STA的最后一个字节上加1；名称尾4位和密码尾6位均取同一AP MAC。`ap-password`工具必须传热点BSSID，不能用STA MAC代替，也不需要再对BSSID手动加1。依据为固定SDK的mac_addr.c及 [乐鑫MAC说明](https://docs.espressif.com/projects/esp-idf/en/v5.5.1/esp32c3/api-reference/system/misc_system_api.html#mac-address)。
- 默认配网页面为 http://192.168.4.1/provision。若STA网段与AP冲突，AP使用192.168.5.1、172.31.254.1或10.254.254.1中不冲突的地址。提交候选配置后需按响应给出的setup_ip_address重连AP；成功后AP关闭，改用候选静态IP访问设备。
- 配网页面可扫描2.4GHz网络，输入SSID/密码、静态IP、掩码、网关、DNS和设备名称。支持开放网络、8–63字符密码及64位十六进制PSK。密码不从GET接口返回。
- 候选配置最多验证30秒。必须当前STA关联SSID和实际IP匹配且收到GOT_IP后才写NVS；失败保留原配置并恢复原连接。Wi-Fi掉线按1–30秒退避重连，不清空配置，不触发线圈。
- 长按配网键3秒打开/续期AP，10分钟后撤销敏感权限；已有配置时关闭AP并恢复STA，无配置时保留可重新配网的AP。
- Token查看/重置只在**物理长按开启的AP会话**并从AP本地地址访问时开放。首次自动AP允许填写网络，查看Token前仍需长按配网键3秒。普通STA REST接口不返回原始Token。网络/Token写操作与动作、OTA互斥。
- NVS错误不会自动擦除Flash。保存的网络、Token和时序参数在重启/OTA后保留。若NVS初始化或关键存储结构损坏，设备安全失败，恢复应在用户授权下另行处理。

实体使用时建议先长按并查看/保存Token，再提交网络；成功验证会关闭AP，之后使用静态IP的/control页面。AP密码可离线用 `python3 tools/api_client.py ap-password <BSSID>` 计算，不会连接设备。普通HTTP不提供链路加密，仅在可信局域网使用。

静态IP没有加1或冲突后自动顺延规则：网页原样提交ip_address，固件解析后停止STA DHCP、按原地址配置，只有实际地址与候选地址一致才保存NVS。配网失败保留旧配置，不静默换到下一个IP。若填写值与实际地址有疑问，可长按进入AP，查看配网页面saved_network回填的静态IP；先核对保存值和STA实际值，再决定是否修改配置。

再次长按配网键可以从AP流程重新配置，已保存字段会预填，路由器Wi-Fi密码仍须重新输入；长按本身不清除网络、Token或时序，不等同于恢复出厂。AP成功验证后会关闭，手机切回原局域网访问所填静态IP。

首次未配置时使用APSTA模式保证可扫描；AP的/24与STA子网按实际地址范围判断重叠，覆盖/25等情况。候选验证只确认SSID与本机静态IP，不检测地址冲突或网关/DNS可达性，使用前应人工分配未占用地址。

扫描、物理AP切换、网络/Token写操作与动作/OTA统一互斥。忙时物理长按不切换AP，需在操作结束后重新长按；不会排队线圈动作。Token生成/保存发生在Wi-Fi启动之后，使用官方随机源；首次自动AP不等于已经授予Token敏感权限。
