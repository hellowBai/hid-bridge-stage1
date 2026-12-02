# HID-Bridge 板子使用手册

ESP32-S3-N16R8 做的一块 **WiFi / 串口 → 蓝牙 HID 桥**板：主机通过串口或 HTTP 下指令，
板子用 BLE HID（键盘 + 鼠标）把输入打进对面电脑。

本文件是「从零到能打字」的完整操作说明，包含烧录、工具、指令表和踩过的坑。
所有命令都在项目根目录 `/Users/allen/Documents/project/鼠标模拟` 下执行。

---

## 0. 现状（2026-11-30）

| 能力 | 状态 |
|---|---|
| BLE HID 键盘（打字） | ✅ 已实测，Windows 上 `t` 命令成功打出 `aaaa` |
| BLE HID 鼠标（移动/点击） | ✅ 描述符已包含，开机演示会画方块并点击一次 |
| 串口控制通道 | ✅ `r i n s t T w W l p` 全部可用 |
| WiFi + HTTP RPC | ✅ `/state` `/type` `/key` `/move` `/click` 全套，配 `tools/hidrpc.py` 客户端 |
| WiFi 与 BLE 共存 | ✅ WiFi 连上后 `enc=2 conn=1`，键盘仍可用 |
| macOS 系统级配对 | ⚠️ 系统能识别为 Keyboard，但配对入口受限于 macOS UI，用手机/Windows 更省事 |

---

## 1. 硬件

- 板子：**ESP32-S3-WROOM-1 N16R8**（16 MB Flash + 8 MB OPI PSRAM）
- 连接：USB-C 直连 Mac，串口 115200 8N1
- 串口节点：`/dev/cu.usbmodem*`（出现 `/dev/cu.usbmodemXXXX` 即识别成功）

```bash
ls /dev/cu.usbmodem*        # 有输出 = 板子在线
```

> 若一个都没有：换线（很多线只有电没有数据）、换口、或按住 BOOT 再点 RST 进下载模式。

---

## 2. 快速开始（三步）

```bash
# 1) 云编译（改动代码后；没改代码可跳过）
python3 测试/tools/ci_build.py --retry 3 --interval 900 --msg "说明这次改了什么"

# 2) 烧录（只写 app 分区，保留配对信息）
python3 测试/tools/flash_now.py --env boardtest --read 20

# 3) 让板子打一次字（对端开着记事本/输入框）
python3 测试/tools/serial_cmd.py t --read 5
```

---

## 3. 烧录固件

### 3.1 为什么必须云编译

本机没有装 PlatformIO 工具链（`pio` 不可用），编译跑在 GitHub Actions 上：

- 仓库：`hellowBai/hid-bridge-stage1`（私有）
- 工作流：`.github/workflows/test-build.yml`
- 本地镜像：`中间产物/cloud-build-repo/`（脚本会自动 `rsync` + commit + push）

`测试/tools/ci_build.py` 做的事：

1. 把本地 `测试/firmware/`、`lib/`、`boards/` 同步进仓库
2. `git add -A tests .github lib boards` → commit → push
3. 显式发 `workflow_dispatch`（保证「没改文件也想重编」也能触发）
4. 轮询运行状态，成功后下载 artifact 到 `测试/build/`
5. **失败自动抓日志尾部打印，等 `--interval` 秒重试，最多 `--retry` 次**

```bash
python3 测试/tools/ci_build.py                          # 默认重试 4 次、间隔 900s
python3 测试/tools/ci_build.py --retry 3 --interval 900 --msg "fix: xxx"
```

产物（`测试/build/`）：

| 文件 | 用途 |
|---|---|
| `merged.bin` | 整片镜像，从 `0x0` 写（**会擦 NVS**） |
| `firmware.bin` | 仅 app，写 `0x10000`（**推荐**） |
| `bootloader.bin` | 写 `0x0` |
| `partitions.bin` | 写 `0x8000` |

### 3.2 烧录

```bash
python3 测试/tools/flash_now.py --env boardtest --read 20   # 默认只写 app
python3 测试/tools/flash_now.py --env boardtest --full      # 整片（慎用，见下）
python3 测试/tools/flash_now.py --list                      # 看有哪些镜像
```

其他参数：`--bin PATH` 指定镜像、`--baud N` 波特率（默认 460800）、`--read 0` 不读串口。

**为什么默认只写 app**：`merged.bin` 从 `0x0` 开始写，会覆盖 `nvs`(0x9000) 和 `otadata`(0xE000)。
NVS 里存着 **BLE 配对密钥**和**地址盐值**，整片烧一次就等于单方面解绑，
主机下次连接必然报 `Peer removed pairing information`。实测：只写 app，烧完 `addr_salt` 保持不变。

### 3.3 手动烧录（脚本坏了时的兜底）

```bash
# 先装工具（一次性）
python3 -m pip install esptool pyserial

# 只写 app
esptool --chip esp32s3 -p /dev/cu.usbmodem* -b 460800 \
        --before default-reset --after watchdog-reset \
        write-flash --flash-size 16MB 0x10000 测试/build/firmware.bin

# 整片
esptool --chip esp32s3 -p /dev/cu.usbmodem* -b 460800 \
        --before default-reset --after watchdog-reset \
        write-flash --flash-size 16MB 0x0 测试/build/merged.bin
```

> 必须用 `--after watchdog-reset`，`hard-reset` 在这块板上不起作用：
> RTS 脉冲不会真正重启，芯片会停在 stub 里，表现为「有串口但一声不响」。

### 3.4 卡在 ROM 下载模式怎么办

`esptool` 打印 `Wrong boot mode detected` 或一直 `connecting...`：

1. 按住 **BOOT**，点一下 **RST**，松开 BOOT，再跑烧录命令
2. 仍然不行就拔插 USB 再来

**不要**在运行时手工拉 DTR/RTS 做「软复位」——这个板的 DTR→IO0、RTS→EN 接线方式
会让芯片落进下载模式并卡住。复位请用固件的 `r` 命令。

---

## 4. 串口命令（控制通道）

```bash
python3 测试/tools/serial_cmd.py <命令> --read <秒数>
```

| 命令 | 作用 | 典型用途 |
|---|---|---|
| `r` | 重启板子 | 需要真实上电流程时（地址稳定性测试） |
| `i` | 立刻打印一份状态报告 | 查地址 / 连接数 / 自检结果 |
| `n` | 地址盐值 +1 并重启 | 变成「新设备」，强制主机重新发现 GATT |
| `s` | 地址盐值归零并重启 | 回到已配对的那个身份 |
| `t` | 打一次 `aaaa` + 回车 | **验证链路是否真的能输入** |
| `T` | 切换持续打字（1 行/秒） | 肉眼观察，不用反复发命令 |
| `w` | 启动 WiFi（依次试密码） | 打开 HTTP RPC |
| `W` | 关闭 WiFi | 停止 RPC，把射频让给 BLE |
| `l` | 扫描并列出周围 AP | 判断「密码错」还是「SSID 不在范围内」 |
| `p <ssid> <密码>` | 存入 NVS 并立刻连 | 换网/改密码，**不用重新编译**，密码也不进仓库 |

示例：

```bash
python3 测试/tools/serial_cmd.py i --read 5    # 看当前状态
python3 测试/tools/serial_cmd.py t --read 5    # 打一次字
python3 测试/tools/serial_cmd.py n --read 3    # 换身份
```

返回里关键字段：

```
[T10_ADDR] PASS own=ce:68:c7:83:9f:ed       BLE 地址（主机看到的就是这个）
[GAPT] total=29 conn=2 disc=1 enc=2 st=0     累计连接/断开/加密成功次数，st=SMP 失败码
[ADVS] adv=0 conns=1                         是否在广播 / 当前连接数
[HID]  state=DONE                             WAITING→SENT→DONE
###TEST_END static=10/10                      开机自检通过数
```

---

## 5. 输入数据（两种方式）

### 5.1 串口（默认，最可靠）

见上一节 `t` / `T`。串口只传控制字符，**真正的输入走蓝牙 HID**，所以对面电脑看到的是
一个标准键盘，不需要装任何驱动。

### 5.2 WiFi + HTTP RPC

WiFi 凭据有两种来源：

1. **编译期注入（云编译）**：GitHub Actions 从仓库 Secrets 读取，作为编译宏烧进固件。
2. **运行时覆盖（串口 `p` 命令）**：`p <ssid> <password>` 写入 NVS，掉电不丢，且优先于编译期的值。

源码里只有占位符 `YOUR_WIFI_SSID` / `YOUR_WIFI_PASSWORD`，真实口令不出现在源码或 git 历史中。本地直编未注入宏时会尝试连占位符网络，只能用 `p` 命令覆盖。

云编译参数来自仓库 Secrets：

- `WIFI_SSID` → 宏 `BOARD_WIFI_SSID`
- `WIFI_PWD` → 宏 `BOARD_WIFI_PWD`

换网或改密码，走串口 `p` 命令即可，不用重新编译：

```bash
python3 测试/tools/serial_cmd.py "p <ssid> <password>" --read 20
# 凭据写进 NVS，掉电不丢，且不会出现在 git 里
```

**开机自动连**（NVS 凭据优先，其次编译期值），不用再发 `w`（`w` 仍可强制重试，`W` 停止）。日志：

```
[WIFI] connecting ssid="<configured>" pw_len=<n> heap=<n>
[WIFI] CONNECTED ip=192.168.x.x rssi=-21 ch=1
```

接线/复位后约 40 秒才连上：固件先跑完 T1–T10 与上分区写测，WiFi 才开始抢射频。

手动触发（凭据刚写入、或第一次开机时）：

```bash
python3 测试/tools/serial_cmd.py w --read 25
```

看不到目标 AP 时先扫一遍：

```bash
python3 测试/tools/serial_cmd.py l --read 20
# [WIFI] scan found=12
#   [ 1] <configured-ssid>  rssi= -21 ch= 1 enc   <== target
```

拿到 IP 后（**先在电脑上连同一个 WiFi**）：

| 接口 | 行为 | 示例返回 |
|---|---|---|
| `GET /state` | 状态快照 | JSON：`fw/up_ms/hid/connected/ble_addr/salt/ip/rssi/ch` |
| `GET /type?t=<text>[&ms=<n>]` | 打一段 ASCII 文本（URL 编码），省略 `t` 打 `aaaa\r`；`ms` 为每字符间隔（默认 8，2–250） | `typed 5/5 chars (ms=8)` |
| `GET /key?code=<usage>&mod=<bitmap>[&hold=1\|0]` | 按一个键；`mod` 为修饰键位图，`hold=1` 只按下 / `hold=0` 只抬起 | `key code=0x0C mod=0x01 ok` |
| `GET /move?dx=<n>&dy=<n>[&wheel=<n>]` | 鼠标相对移动（自动按 ±127 分片） | `moved dx=120 dy=-40 wheel=0` |
| `GET /click?btn=left\|right\|middle[&press=1\|0]` | 鼠标点击，`press` 可拆成按下/抬起 | `btn=0x02 ok` |
| `GET /autotype` | 切换持续打字（调试用） | `autotype ON/OFF` |
| `GET /report` | 把状态报告打到串口 | `report printed to serial` |
| `GET /ble` | BLE 可见性快照 | JSON：`name/addr/adv/wanted/connected/conns/enc_events/salt/hidden` |
| `GET /adv?on=0\|1` | 停 / 启广播 = 隐藏 / 可被搜索 | `advertising OFF (hidden)` |
| `GET /close` | 断开当前主机（换主机时用） | `closed 1 host link(s)` / `409 no host connected` |
| `GET /ident?new=0\|1` | 换身份（salt+1 或归零）并重启 | `salt=3, rebooting` |

`/adv?on=0` 会让设备从所有扫描器里消失，但**不影响已经建立的连接**（HID 照常能打字）；
`on=1` 立刻恢复广播。固件里有个 300ms 的守卫在 loop 里反复维持这个状态，因为
库会在每次断开时自动重启广播——没有守卫的话「隐藏」只持续到下次断连。

`/ident?new=1` 会写入新的 salt 并**重启**，BLE 地址随之改变，主机必须重新配对。
换身份的原因见 §9：主机按地址缓存 GATT 表，加了新服务只能靠换地址逼它重新发现。

未连主机时所有注入接口返回 `409 no host connected`，不会静默丢包。

`mod` 位图：`1=LCtrl 2=LShift 4=LAlt 8=LGui 16/32/64/128=右侧同名键`。
常用键码：`0x04..0x1D` = `a..z`，`0x1E..0x27` = `1..0`，`0x28=Enter`
`0x29=Esc` `0x2A=Backspace` `0x2B=Tab` `0x2C=Space`，方向键 `0x4F..0x52`。

自带的客户端把参数解析、URL 编码和代理绕过都做好了：

```bash
IP=192.168.10.106        # 换成日志里的实际地址，或 export HID_HOST=...

python3 测试/tools/hidrpc.py --host $IP state
python3 测试/tools/hidrpc.py --host $IP type "hello world"
python3 测试/tools/hidrpc.py --host $IP tap enter
python3 测试/tools/hidrpc.py --host $IP combo ctrl v      # 粘贴
python3 测试/tools/hidrpc.py --host $IP key 0x0c 0x01     # Ctrl+I，等价写法
python3 测试/tools/hidrpc.py --host $IP move 120 -40 --wheel -3
python3 测试/tools/hidrpc.py --host $IP click right
python3 测试/tools/hidrpc.py --host $IP press left        # 拖拽起手
python3 测试/tools/hidrpc.py --host $IP release left
```

退出码：`0` 成功、`1` 板子回了错误（409 = 主机没连上）、`2` 板子不可达——
可以直接当断言用。

只想要裸 HTTP 也行：

```bash
curl -s --noproxy '*' http://$IP/state
curl -s --noproxy '*' "http://$IP/type?t=hello"
curl -s --noproxy '*' "http://$IP/move?dx=200&dy=0"
```

这就是「WiFi 写入 → 蓝牙输出」的桥：任何能发 HTTP 的程序（脚本、手机、另一台电脑）
都能变成这个键盘/鼠标的输入源。

### 5.3 网页控制台

不想敲命令就用这个：它在本地起一个小服务，页面同源反代 `/api/*` 到板子
（同源才没有 CORS 和 `file://` 限制），能看状态、发文本、点快捷键、拖鼠标、
开关蓝牙可见性。

```bash
python3 测试/tools/webui.py --open             # 前台跑，关终端即停
python3 测试/tools/webui.py --daemon           # 后台常驻，日志 /tmp/webui.log
python3 测试/tools/webui.py --board 192.168.1.23 --daemon   # 板子换了 IP
```

`--daemon` 用两次 fork + `setsid()` 脱离会话：**不会**在关终端、或启动它的
进程退出时被杀（之前用普通后台任务起，会话一中断服务就跟着没了）。

#### 用法

1. 板子先连上 WiFi（新固件开机自连，`/state` 能看到 `ip`）。
2. 电脑连同一个 WiFi，起服务：`python3 测试/tools/webui.py --open`，浏览器会打开
   `http://127.0.0.1:8787`（服务只监听回环，局域网里别人打不开）。
3. 顶部状态栏每秒刷新：**已连接 / IP / RSSI / salt / 在线时长**。
   - 「未连接主机」= 还没有电脑通过蓝牙连上它，此时发任何输入都会返回 `409`。
4. 五个卡片各管一件事：

| 卡片 | 能做什么 | 说明 |
|---|---|---|
| 文本 | 输入任意 ASCII → 「发送」/「发送并回车」（`Ctrl+Enter`） | 等价 `GET /type?t=` |
| 快捷键 | 28 个常用组合（`Ctrl+C/V/Z`、方向键、`F1–F12`…） | 等价 `GET /key?code=&mod=` |
| 键盘 | 在页面空白处直接敲真键盘 | 浏览器 `KeyboardEvent.code` → HID usage，修饰键自动带上；光标在文本框里时不劫持 |
| 鼠标 | 中间方块按住拖动 = 移动指针；左/中/右键按住不放可拖拽；滚轮上下 | 累积位移每 40ms 发一次 `/move`，避免 60 请求/秒打爆板子的单连接 |
| 蓝牙可见性 | 设备名/地址/广播/主机连接/加密握手；「允许被搜索」「隐藏（停广播）」「断开当前主机」「换新身份」 | 见下方说明 |

5. 想把控制权交给另一台电脑：先点 **断开当前主机**（`/close`），
   蓝牙列表里立刻又能搜到 `HID-Bridge-Test`；另一台配对即可。
   反过来，**被连着的时候它不广播**，所以别的机器搜不到是正常的，不是坏了。

#### 常见问题

| 现象 | 原因 / 处理 |
|---|---|
| 页面打得开，但一点按钮就「未连接主机」 | 蓝牙还没连上。看状态栏 `connected`，或 `hidrpc.py ble` |
| 发英文变汉字（`sdf` → 士大夫） | 主机输入法是中文，把拼音转成了候选词。切英文/半角即可，不是编码问题 |
| 长文本中间缺字 | 打字太快，主机处理不过来；用 `hidrpc.py type "..." --ms 80` |
| 关掉终端后页面 502 | 前台模式被杀了；改用 `--daemon` |
| 板子换了 IP | `--board <新IP>` 重启服务 |
| 浏览器提示不安全/被拦 | 服务只绑 `127.0.0.1`，用 `http://127.0.0.1:8787` 而不是 `localhost` 以外的地址 |

> WiFi 和 BLE 共用一颗 2.4 GHz 射频。WiFi 起来后务必复测 `t`，确认 HID 仍然可用
> （吞吐和延迟会有变化）。串口始终是兜底通道。

---

## 6. 开机自检（T1–T10）

上电自动跑，结果打印在串口，末尾一行 `###TEST_END static=N/10`。

| 用例 | 检查内容 |
|---|---|
| `T1_CHIP` | 芯片型号/核数/主频/SDK/堆 |
| `T2_FLASH` | Flash 容量 ≥ 16 MB |
| `T3_FLASH_UPPER` | 测试分区 `testbd` 可读可擦 |
| `T4_PSRAM` | PSRAM 容量 + 全片读写校验（含 CRC 和 walking 测试） |
| `T5_HEAP` | 内部 RAM / PSRAM 空闲量 |
| `T6_PART` | 分区表 app 项与 magic |
| `T7_BLE` | BLE 协议栈初始化、设备名 |
| `T8_GATT` | `0x1812/0x180A/0x180F` 服务句柄、6 个特征句柄、`0x2908`、Notify、report map 长度 |
| `T9_ADV` | 广播包含 Flags/Appearance/UUID16 0x1812/完整名称 |
| `T10_ADDR` | 广播地址 == efuse MAC ^ salt \| 0xC0，随机静态位合法 |

T8 失败通常意味着 **GATT 表根本没建立**（服务句柄为 0），这时主机永远看不到 HID 服务。

---

## 7. 工具清单（`测试/tools/`）

| 文件 | 作用 |
|---|---|
| `ci_build.py` | 云编译 + 失败重试 + 下载产物 |
| `flash_now.py` | 烧录（默认只写 app）+ 回读串口 |
| `serial_cmd.py` | 发单字符命令，不碰 DTR/RTS |
| `check_addr_stable.py` | 连续重启比对 BLE 地址是否稳定 |
| `check_host_link.py` | 用 `system_profiler` 判断系统侧是否真的连上 |
| `enter_rom.py` | 强制进入 ROM 下载模式（救砖用） |
| `scan_adv.py` | CoreBluetooth 扫广播（受 TCC 限制，一般不用） |
| `publish_and_build.py` | 老版发布/编译脚本（已被 `ci_build.py` 取代） |
| `HIDProbe.app` / `HIDProbe.swift` | macOS 主机侧探针：连上后断言 0x1812、读 report map、订阅 0x2A4D |
| `BTPair.app` / `btpair.swift` | IOBluetooth 配对/列已配对设备（纯 BLE 设备不适用，仅供诊断） |
| `HIDClicker.app` / `HIDClicker.swift` | 合成鼠标/键盘事件，驱动系统设置 UI（需辅助功能授权） |

macOS 专用工具的两个硬约束（踩过）：

- 访问蓝牙的进程必须是**打包成 .app** 的，命令行裸进程会被系统 `SIGKILL`（rc=134）
- `swiftc` 必须带 `-target arm64-apple-macosx13.0`，否则 minos 版本高于本机会拒绝启动

---

## 8. 故障排查

| 现象 | 根因 | 处理 |
|---|---|---|
| **另一台电脑/手机搜不到设备** | **板子已被某台主机连着**：BLE 外设同时只服务一台主机，连接期间按规范不广播。常见于 macOS 自动回连（`system_profiler` 里能看到 `HID-Bridge-Test … Connected`） | 先 `GET /close`（或页面「断开当前主机」）释放链路，它会立刻重新广播；要长期只给一台机用，就在其余机器上删掉配对 |
| 发出去是 `sfsfsdfqe21`，主机上出现 `士大夫企鹅` 之类的汉字 | 主机输入法处于中文模式，把拼音转成了候选词，数字还被当成选词键。HID 只发按键码，没有编码可错 | 主机切英文/半角（`Shift` 或 `Ctrl+Space`）；或 `hidrpc.py type "..." --ms 80` 放慢节奏 |
| 长文本中间缺字 | 打字太快，主机（输入法/RDP/慢 USB）处理不过来 | `--ms 80`（或直接 `&ms=80`）放慢；默认 8ms ≈ 60 字符/秒 |
| 重启后没网、`/state` 不通 | 老固件 WiFi 靠手动 `w` 启动，重启即丢 | 新固件**开机自动连**（约 40s，先跑完自检）；老固件发 `w` |
| 主机报 `Peer removed pairing information` | 烧了 `merged.bin` 擦了 NVS，主机还留着旧密钥 | 主机删掉设备；以后只用 `flash_now.py` 默认（app-only） |
| 已连接但打不出字 | 1) 演示已跑完没人看到 2) 链路未加密 3) 主机没建 HID 设备 | 发 `t` 复测；看 `[GAPT] enc=`；看 `[HID] state=` |
| `enc=0` 一直是明文 | 外设没主动请求加密 | 库已在 `onConnect` 调 `NimBLEDevice::startSecurity()`，若仍 0 查 SMP 失败码 `st=` |
| 蓝牙面板没有「连接」按钮 | appearance 是 `0x03C0`（通用 HID），或 GATT 表为空 | appearance 改 `0x03C1`；确认 `T8_GATT` 句柄非 0 |
| 改了服务但主机看不到新服务 | macOS 按**地址**缓存 GATT 表 | 发 `n` 换地址，让它当新设备重新发现 |
| `RESET 4 PANIC`（发 `w` 后） | 两次原因：① WiFi 在 8KB 的 loop 任务里初始化，栈溢出；② 改到 12KB 独立任务后仍崩在 `WiFi.setSleep(false)` | 已删除 `setSleep` 调用，WiFi 起在 12KB 任务里；若再崩看最后一行 `[WIFI] step N` |
| 烧录时卡 `connecting...` | 芯片在 ROM/下载模式 | 按住 BOOT 点 RST 后重试；或拔插 USB |
| 设置面板点了没反应 | 设置窗口被别的窗口盖住，点击落到别处 | 先 `open -a "System Settings"` 置前再点 |

---

## 9. 已知限制

- macOS 的系统级配对入口只在系统设置 UI 里，CoreBluetooth 没有配对 API；
  自动化验证请用 `HIDProbe.app`（CB 客户端视角）或直接换 Windows/手机测。
- IOBluetooth（`BTPair.app`）走 BR/EDR，对纯 BLE 设备无效（`kIOReturnTimeout`）。
- 固件演示（画方块 + `TEST OK`）在**每次连接**时跑一次，跑完不会重跑；
  验证输入请用 `t` 命令，别等演示。

---

## 10. 改动固件时要注意

1. `lib/CompositeHID/` 和 `lib/NimBLE-Arduino/` 是 vendored 库，改动要和上游 PR 对齐
   （已发现上游缺 `startServices()`、断开不重广播、不主动请求加密）。
2. 改完必须 `ci_build.py` 触发编译——本地没有工具链。
3. 新增服务/特征后，老设备需要用 `n` 换地址才会被重新发现。
4. 烧录一律 app-only，除非明确要重刷分区表。

---

## 11. 实机验证记录（2026-11-30 01:05）

| 项 | 结果 |
|---|---|
| WiFi 连接 | `[WIFI] CONNECTED ip=192.168.10.106 rssi=-19 ch=1` |
| 板子看到的 AP | `[WIFI] scan found=12`，目标 SSID rssi=-21 ch=1（就在旁边） |
| HTTP `/state` | `{"fw":"boardtest-v1","hid":"DONE","connected":true,"ble_addr":"ce:68:c7:83:9f:ed","salt":2,"ip":"192.168.10.106","rssi":-21,"ch":1}` |
| HTTP `/type` | `typed aaaa\r`，设备侧 `enc=2 conn=1` |
| HTTP `/autotype` | `autotype ON` → 再请求 `autotype OFF` |
| WiFi + BLE 共存 | ✅ WiFi 起来后 HID 仍 `state=DONE`、`enc=2`，键盘可用 |

两个「看起来像密码错」的坑，排查顺序记下来：

1. 先 `l` 扫一遍，确认目标 SSID 在不在范围里（本次 rssi=-21，说明就在旁边）。
2. 能扫到但连不上，才是密码问题；密码用 `p <ssid> <密码>` 直接写进 NVS 试，不用重编译。

`WiFi.setSleep(false)` 是导致 `RESET 4 PANIC` 的真正元凶：

- 第一次 `w` 就 panic，日志停在 `[WIFI] step 2: sleep=off`
- 把它移到 12KB 独立任务后**仍然**崩在同一行 → 与栈大小无关，是 `esp_wifi_set_ps()` 在接口还没起来时被调用
- 删掉该调用后 WiFi 正常；代价只是 modem sleep 带来一点延迟，控制通道有串口兜底，可以接受
