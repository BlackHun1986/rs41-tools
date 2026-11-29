#!/usr/bin/env python3
"""EG 모듈 3세트가 /api/flight 의 올바른 슬롯에 들어갔는지 검사."""
import json
import sys

def main():
    d = json.load(open(sys.argv[1], encoding="utf-8"))
    st = d.get("status") or {}
    mods = st.get("eg_modules") or []
    if len(mods) != 3 or not all(m.get("has") for m in mods):
        print("status.eg_modules unexpected:", mods, file=sys.stderr)
        return 1
    b = [m.get("battery_v") for m in mods]
    # 샘플 마지막 프레임: 모듈1 ~0.12–0.21 V, 모듈2 ~3.0 V, 모듈3 ~2.85 V
    if b[0] is None or abs(b[0] - 0.17) > 0.15:
        print("module 1 battery unexpected:", b, file=sys.stderr)
        return 1
    if b[1] is None or abs(b[1] - 3.0) > 0.5:
        print("module 2 battery unexpected:", b, file=sys.stderr)
        return 1
    if b[2] is None or abs(b[2] - 2.85) > 0.3:
        print("module 3 battery unexpected:", b, file=sys.stderr)
        return 1
    if abs(b[0] - b[1]) <= 1.0:
        print("modules 1/2 not distinct:", b, file=sys.stderr)
        return 1
    pts = d.get("points") or []
    if not pts:
        print("no points", file=sys.stderr)
        return 1
    pt = pts[0].get("eg_modules") or []
    if (len(pt) != 3 or pt[0].get("index") != 1 or pt[1].get("index") != 2 or pt[2].get("index") != 3):
        print("point[0] indices unexpected:", pt, file=sys.stderr)
        return 1
    if abs((pt[0].get("battery_v") or 0) - 0.12) > 0.02:
        print("point[0] module 1 battery:", pt[0], file=sys.stderr)
        return 1
    if abs((pt[1].get("battery_v") or 0) - 3.30) > 0.02:
        print("point[0] module 2 battery:", pt[1], file=sys.stderr)
        return 1
    if abs((pt[2].get("battery_v") or 0) - 2.85) > 0.02:
        print("point[0] module 3 battery:", pt[2], file=sys.stderr)
        return 1
    print("eg3 slots ok", b)
    return 0

if __name__ == "__main__":
    sys.exit(main())
