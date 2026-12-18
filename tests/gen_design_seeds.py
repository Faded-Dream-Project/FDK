"""Generate settings parser inputs alongside the image and font seeds."""
from pathlib import Path
import struct
import sys

from fake_portal import INTERFACE, NAMESPACE, PATH, pad, settings
from fake_sni_watcher import le_msg, method_return, wstr

out = Path(sys.argv[1])
(out / "design.fdktheme").write_text("window_bg=#14141f\naccent=#8c23da\npad=8\ncard=#f0e2cc\n")
(out / "little.xsettings").write_bytes(settings("<"))
(out / "big.xsettings").write_bytes(settings(">"))
body = pad(pad(wstr(NAMESPACE)) + wstr("color-scheme") + b"\001u\0") + struct.pack("<I", 1)
(out / "scheme.portal").write_bytes(le_msg(6, 4, "SettingChanged", body, PATH, INTERFACE, sig="ssv"))
call = le_msg(4, 1, "ReadOne", path=PATH, iface=INTERFACE)
body = pad(b"\005(ddd)\0", 8) + struct.pack(">ddd", .25, .5, .75)
(out / "accent.portal").write_bytes(method_return(1, call, b"v", body, order=">"))
