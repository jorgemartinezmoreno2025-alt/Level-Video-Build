# Renombra cada archivo de media/ al identificador que usa el mod
import pathlib

EXTS = {".png", ".jpg", ".jpeg", ".mp4"}
for path in pathlib.Path("media").iterdir():
    if not path.is_file() or path.suffix.lower() not in EXTS:
        continue
    value = 1469598103934665603
    for byte in path.read_bytes():
        value = ((value ^ byte) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    target = path.with_name(f"{value:016x}{path.suffix.lower()}")
    if target != path:
        path.replace(target)
