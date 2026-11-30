#!/usr/bin/env python3
"""Drive the board over WiFi: one HTTP GET per action, no serial cable needed.

The board exposes a tiny RPC surface on port 80 (see 测试/README.md):

    GET /state                                   -> JSON link state
    GET /type?t=<text>                           -> type ASCII text
    GET /key?code=<usage>&mod=<bitmap>[&hold=1|0] -> one key / chord
    GET /move?dx=<n>&dy=<n>[&wheel=<n>]          -> relative pointer motion
    GET /click?btn=left|right|middle[&press=1|0] -> mouse button
    GET /report                                  -> dump ATT table to serial
    GET /ble                                     -> BLE visibility snapshot
    GET /adv?on=0|1                              -> hide / become discoverable
    GET /close                                   -> drop the current host link
    GET /ident?new=0|1                           -> new address + reboot

Usage:
    python3 测试/tools/hidrpc.py state
    python3 测试/tools/hidrpc.py type "hello world"
    python3 测试/tools/hidrpc.py key 0x0c 0x01        # Ctrl+I
    python3 测试/tools/hidrpc.py move 120 -40
    python3 测试/tools/hidrpc.py click right
    python3 测试/tools/hidrpc.py press left / release left

    # names instead of raw usages (US layout, same map as the firmware)
    python3 测试/tools/hidrpc.py tap a
    python3 测试/tools/hidrpc.py combo ctrl v

    # is it even visible / can it be found?
    python3 测试/tools/hidrpc.py ble
    python3 测试/tools/hidrpc.py adv off        # stop advertising (hidden)
    python3 测试/tools/hidrpc.py adv on         # advertising again
    python3 测试/tools/hidrpc.py close          # release whoever holds the link
    python3 测试/tools/hidrpc.py ident new      # new BLE address + reboot
    python3 测试/tools/hidrpc.py ident reset    # back to salt 0 + reboot

The host defaults to 192.168.10.106; override with --host or HID_HOST.
Exit code 0 = HTTP 200, 1 = the board answered with an error (e.g. 409 when no
host is connected over BLE), 2 = the board is unreachable.
"""
import argparse
import os
import sys
import urllib.parse
import urllib.request

DEFAULT_HOST = os.environ.get("HID_HOST", "192.168.10.106")

# Modifier bitmap, identical to KeyboardHIDCodes.h.
MODS = {
    "ctrl": 0x01, "lctrl": 0x01, "shift": 0x02, "lshift": 0x02,
    "alt": 0x04, "lalt": 0x04, "gui": 0x08, "cmd": 0x08, "win": 0x08,
    "rctrl": 0x10, "rshift": 0x20, "ralt": 0x40, "rgui": 0x80,
}

# Named keys -> HID usage, for the ones a tester actually reaches for.
NAMED = {
    "enter": 0x28, "return": 0x28, "esc": 0x29, "escape": 0x29,
    "backspace": 0x2A, "tab": 0x2B, "space": 0x2C,
    "up": 0x52, "down": 0x51, "leftarrow": 0x50, "rightarrow": 0x4F,
}
NAMED.update({f"f{i}": 0x39 + i for i in range(1, 13)})   # f1=0x3A .. f12=0x45


def usage_of(token):
    """'a' -> 0x04, 'enter' -> 0x28, '0x0c' -> 12."""
    t = token.strip().lower()
    if t in NAMED:
        return NAMED[t]
    if len(t) == 1 and "a" <= t <= "z":
        return 0x04 + (ord(t) - ord("a"))
    return int(t, 0)


def call(host, path, timeout=8.0):
    url = f"http://{host}{path}"
    # Never let a system proxy intercept a LAN address.
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(url, timeout=timeout) as r:
            body = r.read().decode("utf-8", "replace")
            print(body.rstrip())
            return 0
    except urllib.error.HTTPError as e:
        body = e.read().decode("utf-8", "replace").strip()
        print(f"HTTP {e.code}: {body}", file=sys.stderr)
        if e.code == 409:
            print("(host is not connected over BLE -- pair/connect it first)",
                  file=sys.stderr)
        return 1
    except Exception as e:  # noqa: BLE001 - unreachable board, print and move on
        print(f"unreachable {host}: {e}", file=sys.stderr)
        return 2


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default=DEFAULT_HOST)
    sub = ap.add_subparsers(dest="cmd", required=True)

    sub.add_parser("state")
    sub.add_parser("report")
    sub.add_parser("ble")
    sub.add_parser("close", help="drop the host holding the BLE link")

    p_adv = sub.add_parser("adv", help="hide or expose the device to scanners")
    p_adv.add_argument("mode", choices=["on", "off"])

    p_ident = sub.add_parser("ident", help="change BLE address (reboots)")
    p_ident.add_argument("mode", choices=["new", "reset"])

    p_type = sub.add_parser("type")
    p_type.add_argument("text", nargs="+")
    p_type.add_argument("--ms", type=int, default=None,
                       help="per-char hold/gap in ms (2-250); raise it when the "
                            "host swallows keys (input method, RDP, slow USB)")

    p_key = sub.add_parser("key")
    p_key.add_argument("code", help="HID usage, hex or decimal")
    p_key.add_argument("mod", nargs="?", default="0",
                       help="modifier bitmap, hex or decimal")
    p_key.add_argument("--hold", choices=["1", "0"], default=None,
                       help="1=press only, 0=release only, omit=full tap")

    p_tap = sub.add_parser("tap")
    p_tap.add_argument("name", help="a..z, enter, esc, tab, f1..f12, or 0x..")

    p_combo = sub.add_parser("combo")
    p_combo.add_argument("parts", nargs="+",
                         help="modifiers then one key, e.g. ctrl shift t")

    p_move = sub.add_parser("move")
    p_move.add_argument("dx", type=int)
    p_move.add_argument("dy", type=int, nargs="?", default=0)
    p_move.add_argument("--wheel", type=int, default=0)

    p_click = sub.add_parser("click")
    p_click.add_argument("btn", nargs="?", default="left",
                         choices=["left", "right", "middle", "back", "forward"])

    for name in ("press", "release"):
        p = sub.add_parser(name)
        p.add_argument("btn", nargs="?", default="left",
                       choices=["left", "right", "middle", "back", "forward"])

    a = ap.parse_args()

    if a.cmd == "state":
        return call(a.host, "/state")
    if a.cmd == "report":
        return call(a.host, "/report")
    if a.cmd == "ble":
        return call(a.host, "/ble")
    if a.cmd == "close":
        return call(a.host, "/close")
    if a.cmd == "adv":
        return call(a.host, "/adv?on=" + ("1" if a.mode == "on" else "0"))
    if a.cmd == "ident":
        return call(a.host, "/ident?new=" + ("1" if a.mode == "new" else "0"))
    if a.cmd == "type":
        q = "/type?t=" + urllib.parse.quote(" ".join(a.text))
        if a.ms is not None:
            q += f"&ms={a.ms}"
        return call(a.host, q)
    if a.cmd == "key":
        q = f"/key?code={int(a.code, 0)}&mod={int(a.mod, 0)}"
        if a.hold is not None:
            q += f"&hold={a.hold}"
        return call(a.host, q)
    if a.cmd == "tap":
        return call(a.host, f"/key?code={usage_of(a.name)}&mod=0")
    if a.cmd == "combo":
        mod = 0
        for tok in a.parts[:-1]:
            if tok.lower() not in MODS:
                print(f"not a modifier: {tok}", file=sys.stderr)
                return 1
            mod |= MODS[tok.lower()]
        return call(a.host, f"/key?code={usage_of(a.parts[-1])}&mod={mod}")
    if a.cmd == "move":
        return call(a.host, f"/move?dx={a.dx}&dy={a.dy}&wheel={a.wheel}")
    if a.cmd == "click":
        return call(a.host, f"/click?btn={a.btn}")
    if a.cmd in ("press", "release"):
        return call(a.host, f"/click?btn={a.btn}&press={1 if a.cmd == 'press' else 0}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
