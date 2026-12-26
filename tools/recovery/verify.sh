#!/usr/bin/env bash
# verify.sh -- re-check a backup directory against its manifest.json
# usage: ./verify.sh backup/20261023-214921
set -euo pipefail

DIR="${1:-}"
[[ -n "$DIR" && -f "$DIR/manifest.json" ]] || { echo "usage: $0 <backup-dir>"; exit 2; }

python3 - "$DIR" <<'EOF'
import json, hashlib, os, sys

base = sys.argv[1]
m = json.load(open(os.path.join(base, "manifest.json")))
bad = 0

def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(4 << 20), b""):
            h.update(chunk)
    return h.hexdigest()

print(f"backup: {base}")
print(f"device: {m['model']}  serial {m['serial']}  firmware {m['firmware']}")
for p in m["partitions"]:
    f = os.path.join(base, p["file"])
    if not os.path.exists(f):
        print(f"BAD  p{p['part']:<2} {p['name']:<10} missing")
        bad += 1
        continue
    size_ok = os.path.getsize(f) == p["bytes"]
    hash_ok = md5(f) == p["md5"]
    ok = size_ok and hash_ok
    bad += not ok
    print(f"{'OK  ' if ok else 'BAD '} p{p['part']:<2} {p['name']:<10} {p['bytes']:>10} {p['md5']}")

for e in m.get("extra", []):
    f = os.path.join(base, e["name"] + ".img")
    ok = os.path.exists(f) and os.path.getsize(f) == e["bytes"] and md5(f) == e["md5"]
    bad += not ok
    print(f"{'OK  ' if ok else 'BAD '}    {e['name']:<10} {e['bytes']:>10} {e['md5']}")

print(f"\n{bad} problem(s)")
sys.exit(1 if bad else 0)
EOF
