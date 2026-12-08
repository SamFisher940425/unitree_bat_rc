# HTTP API 参考

版本：2026-12-08，固件0.2.6-dev，默认时序500/500/3000ms、长按上限5000ms。第一版仅可信局域网 HTTP；不提供保证开机、关机或 VBUS 自动控制的接口。

## 通用约定

示例基础地址为 http://192.168.1.50/api/v1，使用时替换为设备地址。下面业务接口均需 Authorization: Bearer TOKEN；Token 为每机随机的64位十六进制字符串。GET 不返回原始 Token 或 Wi-Fi 密码。

JSON 写操作使用 Content-Type: application/json，正文1–2048字节，必须是单个对象。拒绝重复键、未定义字段、缺失字段、非整数、越界值。request_id 为1–64个 ASCII 字母、数字、点、下划线或连字符，建议每次人工发起的新操作使用 UUID。OTA 使用原始二进制正文，ID 放在 X-Request-ID 头中。响应 JSON 不缓存。

| 方法 | 路径（相对于 /api/v1） | 成功响应 |
| --- | --- | --- |
| GET | /info | 200，设备、版本、容量和实现边界 |
| GET | /status | 200，当前状态、最近动作和故障 |
| POST | /trigger | 202，新动作或执行中的重复请求；200，已结束的重复请求 |
| GET | /operations/{operation_id} | 200，当前 RAM 中的动作记录 |
| GET | /operations?request_id=ID | 200，只读追踪请求 |
| GET | /config | 200，当前时序和实验保护限制 |
| PUT | /config | 200，完整保存三项时序 |
| POST | /reboot | 202，安全关闭后安排重启 |
| POST | /ota | 202，完整校验并选中镜像后安排重启 |

## 设备与状态

GET /info 返回 device_id、device_name、firmware_version、idf_version、chip_model、flash_size_configured_bytes、operation_record_capacity、history_persistent、hardware_validation_pending、ota_available、ota_slot_bytes。

device_id 为 ubrc- 加 STA MAC 的12位小写十六进制。Flash 字段是构建配置4MB，并非读取实体容量。当前记录容量32、history_persistent=false、hardware_validation_pending=true；OTA 槽各为2,031,616字节。

GET /status：

| 字段 | 类型与说明 |
| --- | --- |
| device_id / firmware_version | 字符串 |
| ip_address / wifi_rssi | STA IPv4 / dBm；未连接时为 null |
| wifi_connected | STA 连接布尔值 |
| battery_mv | 校准后的 H1 后系统电源电压；ADC 无效、无校准或过期时 null |
| usb_vbus_present | GPIO1 经200ms消抖的 VBUS 设计推断；不可用/过期时 null |
| target_power_estimate | likely_on / likely_off / unknown，只作参考 |
| coil_active | GPIO 使能命令状态；不是实际线圈电流测量 |
| ready | 启动软件自检是否通过；还要检查 busy 和 fault |
| busy | 动作或维护（配置、扫描、配网、Token、重启、OTA）互斥区是否占用 |
| operation_state | 当前动作 accepted / short_press / release / long_press；无活跃动作时 idle |
| last_operation | 最近动作完整记录；没有记录时 null |
| ota_active | 是否处于 OTA 互斥区 |
| uptime_s | 当次启动单调时钟秒数 |
| fault | null 或包含 code 的对象：starting / adc_unavailable / low_battery / safety_timeout |
| io | 只读硬件采样详情，见下表；不提供直接设置GPIO或绕过安全保护的入口 |

io字段：coil_en_level为GPIO3焊盘逻辑回读；vbus_input_level为GPIO1原始逻辑；config_key_input_level为GPIO10原始逻辑；config_key_pressed为30ms消抖后的按下状态。板级心跳过期时这四项为null。GPIO3开启输入缓冲用于回读，输出初始仍低；回读不等于电流反馈。

adc_calibrated表示校准驱动是否可用；adc_good_samples为最近一次16次采样中成功读取并校准的次数。至少8次成功且采样新鲜时，adc_raw为平均原始码，adc_pin_mv为ADC引脚校准换算；0.2.5-dev起battery_mv按用户确认的100kΩ/100kΩ分压系数2.0还原（旧150kΩ/100kΩ版本为2.5），否则采样值为null。自0.2.3-dev起取消1800–4500mV有效范围，不因高电压或满量程码拒绝动作/OTA，不对采样或换算电压做软件钳位。0.2.4-dev起动作和OTA欠压门限均为2700mV：低于门限拒绝，等于门限允许通过电压条件；其余校准、样本数、新鲜度、互斥和保护检查独立保留。接地的正常采样显示低电压而不是adc_unavailable。

0.2.4-dev的io增加adc_raw_max（固定12位配置下为4095）、adc_full_scale_samples（最近一批成功采样中达到满量程的次数）、adc_full_scale（至少一次达到满量程）。后两项在采样无效/过期时为null；不参与控制许可，也不改变adc_pin_mv或battery_mv。网页保留换算数值并标注“满量程码换算”。满量程码经官方校准可显示2.835V，这不代表真实输入仅2.835V，也不能证明准确3.3V；硬件饱和丢失的信息无法通过取消软件限制恢复。

VBUS 极性已按修正电路实现，但实体电平与插拔仍待测，不能把设计推断当作确定的电池开关状态。板级监控心跳超过1秒后 ADC/VBUS 不再作为有效状态；ADC 样本最多保留5秒。Type-C 状态变化永不产生动作。

## 单次动作与去重

POST /trigger 仅接受：

~~~json
{"request_id":"a2ae4a6f-61f7-46f7-ae37-d99504dfec31"}
~~~

新请求在认证、安全检查及互斥成功后返回202，HTTP 不等待动作结束。示例响应：

~~~json
{
  "operation_id":"12345678-00000001",
  "request_id":"a2ae4a6f-61f7-46f7-ae37-d99504dfec31",
  "state":"accepted",
  "accepted_ms":12000,
  "started_ms":0,
  "ended_ms":0,
  "timing":{"short_press_ms":500,"release_ms":500,"long_press_ms":3000},
  "error":null,
  "deduplicated":false
}
~~~

operation_id 为8位启动随机标识、连字符和8位计数器。动作依次进入 short_press、release、long_press，终态为 completed 或 failed。完成后 operation_state 回到 idle，完整结果保留在 last_operation/查询记录中。started_ms/ended_ms 未发生时为0；所有毫秒值仅在当次启动内比较。失败 error 包含 code：adc_unavailable、low_battery、safety_timeout、scheduler_late 或 internal_error。

- 一次新请求只执行一次完整序列；完成仅表示 GPIO 序列结束，不保证宇树电池开启或关闭。
- 忙时拒绝新 ID，无等待队列。记录仍在 RAM 时，同一 ID 直接返回原记录，deduplicated=true；动作中202，终态200，不产生新动作。
- 记录按受理顺序环形保留最近32条；不淘汰正在执行的动作。掉电、重启和后续记录覆盖都会失去去重能力。
- trigger 没有时序或目标状态字段。带额外字段的请求返回400；再次请求同一有效 ID 即使配置已改变，也只返回原时序快照。
- **响应丢失时不得自动重新 POST。** 使用 GET /operations?request_id=ID 或已知 operation_id 追踪。404 仅表示当前没有记录，不证明历史未执行；需人工核对。

## 时序配置

GET /config 顶层返回 short_press_ms、release_ms、long_press_ms 和 limits。默认500/500/3000ms，仅用于首次没有times配置的NVS；升级保留已有合法时序，不自动覆盖。旧设备使用下方PUT或控制页保存新值。

PUT /config 必须一次提供全部时序：

~~~json
{"request_id":"cfg-example-001","short_press_ms":500,"release_ms":500,"long_press_ms":3000}
~~~

验证后在维护互斥区保存 NVS，确认提交成功才更新 RAM，返回三项时序和 request_id。动作、OTA 或其他维护进行时返回409。PUT 的 request_id 用于关联响应，不提供动作记录式去重；客户端仍不自动重发，结果不明时 GET /config 核对。

| limits 字段 | 当前实验值 |
| --- | --- |
| short_min_ms / short_max_ms | 50 / 1500 |
| release_min_ms / release_max_ms | 50 / 5000 |
| long_min_ms / long_max_ms | 100 / 5000 |
| max_continuous_on_ms | 5500 |
| max_total_on_ms | 7000（短按+长按；独立 ISR 按实际剩余预算截止） |
| max_sequence_ms | 13000 |
| action_min_battery_mv / ota_min_battery_mv | 2700 / 2700（0.2.4-dev起） |
| sample_max_age_ms | 5000 |
| experimental | true |

时序还必须满足短按+长按≤7000ms、三段总和≤13000ms。当前各字段最大组合为1500/5000/5000ms；独立保护为每个通电段及整个序列保留200ms调度迟到余量，并留额外截止裕量。步骤迟到超过200ms失败关闭；ISR 截止故障保持到重启。这些是软件实验限制，电气、热和实际按键时序尚未实体批准；HTTP 不能放宽独立保护限制。

## 重启与 OTA

POST /reboot 正文为 {"request_id":"reboot-example-001"}。与动作及维护互斥，关闭输出、返回202，约500ms后重启。待重启期间同 ID 返回同一受理状态；重启后记录不保留。

POST /ota 头：

~~~text
Authorization: Bearer TOKEN
Content-Type: application/octet-stream
X-Request-ID: ota-example-001
Content-Length: <应用bin字节数>
~~~

正文必须是本项目 ESP-IDF 生成的 firmware/build/unitree_bat_rc.bin，目标 ESP32-C3、项目名 unitree_bat_rc，带附加 SHA-256。不能上传 bootloader、分区表、ZIP 或合并烧录镜像。长度288字节至实际非运行槽容量；不支持缺失长度/分块编码上传。

先检查认证、电池≥2700mV、有效新鲜 ADC、已通过启动自检、无动作/维护/截止故障，再由独立任务接收。4KiB 缓冲写非运行槽，先检查288字节前缀，完整接收后由 esp_ota_end 和 esp_image_verify 验证；镜像实际长度必须等于正文长度。上传总时限150秒，连续3次5秒接收超时中止；过程中持续检查 ADC、电压和核心任务心跳。

任何接收、写入、校验或安全检查失败均不选择新启动槽，关闭输出、终止写入并释放互斥。只有完整成功才设启动分区，返回202：

~~~json
{"request_id":"ota-example-001","state":"rebooting","image_bytes":876336}
~~~

image_bytes 随产物变化，以上仅示例。成功后互斥保持至约500ms后的重启。OTA 的 request_id 只作响应关联，重复上传不提供历史去重；客户端不得自动重试。若最终响应丢失，先等待重启并 GET /info 核对版本。

新镜像仍处 pending_verify 时至少观察10秒，要求连续3秒软件健康（ADC 校准/采样、板级和动作任务心跳、输出关闭、网络模块初始化）；通过后才调用官方标记有效并开放动作。STA 未连上和电量低本身不作为坏固件判据。15秒内未通过或关键初始化失败则请求官方回滚；确认前异常复位由引导程序处理回滚。没有有效旧镜像或回滚操作失败时保持不就绪、输出关闭，需人工恢复。以上回滚流程已编译，断电/Flash/实体回滚测试尚未执行。

## 配网接口与页面

页面 /control、/update；根路径在 AP 本地地址上显示配网页面，其余显示控制页。/provision 及下列配网接口只允许从活跃 AP 的本地地址访问，不使用业务 Bearer；不开放 CORS。写配网接口必须使用 JSON。详细流程见 [Provisioning.md](Provisioning.md)。

AP判定使用TCP连接的本机目的地址，兼容双栈服务器返回的IPv4和IPv4映射IPv6（::ffff:a.b.c.d），仍须与当前AP的IPv4完全匹配；不以客户端来源网段或Host头授权。Token查看/重置还必须通过物理按键会话授权，STA地址不会因此获得配网权限。

| 方法与路径 | 要求和返回 |
| --- | --- |
| GET /provision/status | AP；设备/AP地址、已存网络（无密码）、config_state、config_error、token_access_allowed |
| GET /provision/scan | AP；networks数组（ssid、rssi、secure），最多20条；维护/动作/OTA时409 |
| POST /provision/config | AP；完整网络字段和request_id，返回202 validating、candidate_ip、setup_ip_address；稍后验证成功才保存 |
| GET /provision/token | 物理长按开启的 AP 会话；返回当前 token |
| POST /provision/token | 同上；正文仅request_id，生成并保存新Token，返回token；保留最近一次成功重置ID，重复ID不再生成 |

网络字段为 ssid、password、device_name、ip_address、netmask、gateway、dns。密码不回读。状态 config_state 为 idle / validating / saved / failed；成功保存后关闭 AP。Token 重置与动作/OTA互斥；响应未知时先 GET 查看，不能自动再次重置。

## 错误响应

应用处理器返回形状如下，能够识别请求 ID 时才附带 request_id：

~~~json
{"error":{"code":"device_busy","message":"Request was not accepted; inspect device status"},"request_id":"example-id"}
~~~

| HTTP | code 示例 |
| --- | --- |
| 400 | invalid_json、invalid_body、invalid_parameter、invalid_request_id、invalid_image_size、upload_interrupted |
| 401 | unauthorized |
| 403 | ap_interface_required、physical_presence_required |
| 404 | operation_not_found |
| 408 | request_timeout、upload_timeout |
| 409 | device_busy、scan_busy |
| 413 | invalid_body、invalid_image_size |
| 415 | unsupported_media_type |
| 422 | low_battery、adc_unavailable、safety_fault、invalid_image_format、wrong_chip、wrong_project、image_hash_required、image_validation_failed、image_length_mismatch |
| 500 | storage_error、out_of_memory、ota_begin_failed、ota_write_failed、boot_selection_failed |
| 503 | not_ready、ota_partition_unavailable |

fault 的 safety_timeout 表示截止锁定；请求拒绝的 safety_fault 表示安全故障。未注册路径、错误方法或 HTTP 协议层错误可能由 ESP-IDF 返回默认错误格式。客户端必须处理断线/非 JSON/非2xx；任何此类响应都不得驱动自动补发。

## 使用示例

Token 从本机环境 BAT_RC_TOKEN 读取，不在示例中填写真实凭据。以下只作调用说明，未向设备执行。

~~~bash
BASE=http://192.168.1.50/api/v1
curl --fail-with-body -H "Authorization: Bearer $BAT_RC_TOKEN" "$BASE/info"
curl --fail-with-body -H "Authorization: Bearer $BAT_RC_TOKEN" "$BASE/status"

# 人工确认需要一次动作后才调用；每个新动作换一个ID，禁止自动重试。
curl --fail-with-body --connect-timeout 5 --max-time 10 \
  -H "Authorization: Bearer $BAT_RC_TOKEN" -H 'Content-Type: application/json' \
  --data '{"request_id":"a2ae4a6f-61f7-46f7-ae37-d99504dfec31"}' "$BASE/trigger"

curl --fail-with-body -H "Authorization: Bearer $BAT_RC_TOKEN" \
  "$BASE/operations?request_id=a2ae4a6f-61f7-46f7-ae37-d99504dfec31"

curl --fail-with-body --connect-timeout 5 --max-time 180 \
  -H "Authorization: Bearer $BAT_RC_TOKEN" -H 'X-Request-ID: ota-example-001' \
  -H 'Content-Type: application/octet-stream' \
  --data-binary @firmware/build/unitree_bat_rc.bin "$BASE/ota"
~~~

正式 Python 客户端：[tools/api_client.py](../tools/api_client.py)，仅标准库，不跟随重定向，不自动重试；所有写操作发送前向 stderr 显示 ID。--url 可传设备根地址或 /api/v1，也可用 BAT_RC_URL；不设置默认目标地址。

~~~bash
python3 tools/api_client.py --url http://192.168.1.50 info
python3 tools/api_client.py --url http://192.168.1.50 status
python3 tools/api_client.py --url http://192.168.1.50 trigger --request-id manual-unique-001
python3 tools/api_client.py --url http://192.168.1.50 operation --request-id manual-unique-001
python3 tools/api_client.py --url http://192.168.1.50 set-config --short 500 --release 500 --long 3000
python3 tools/api_client.py --url http://192.168.1.50 --timeout 180 ota firmware/build/unitree_bat_rc.bin
~~~

写请求传输或响应解析异常抛 UnknownOutcome（CLI退出2），保留 ID；API 非2xx退出1。GET 追踪404不证明动作未发生，未知结果须人工核对。普通写请求 ID 不跨重启、升级或不同 API 提供事务保证。
