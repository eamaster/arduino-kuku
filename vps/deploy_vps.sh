#!/usr/bin/env bash
# =====================================================================
# deploy_vps.sh -- Idempotent OpenClaw VPS Updater for Kuku
#
# Updates on the VPS (zero hardcoded credentials, speeds, or device IDs):
#   1. ~/kuku-bridge/sensors.js        (unified MQTT CLI for all functions)
#   2. ~/kuku-bridge/kuku-robot        (chassis CLI wrapper)
#   3. ~/kuku-bridge/kuku-{fwd,back,left,right,span,stop-motors,us-scan,say,emotion,wifiscan}
#      (thin 2-line wrappers delegating to sensors.js / kuku-robot)
#   4. ~/kuku-bridge/health-notify.js  (env-driven DEVICE/TARGET, 10m boot cooldown, robotText)
#   5. ~/.openclaw/skills/kuku-sensors/SKILL.md
#   6. Restarts user systemd unit `kuku-health-notify.service`
#
# Usage (from dev machine):
#   scp -r vps user@<VPS_HOST>:/tmp/kuku-vps
#   ssh user@<VPS_HOST> "bash /tmp/kuku-vps/deploy_vps.sh"
# =====================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BRIDGE_DIR="${KUKU_BRIDGE_DIR:-$HOME/kuku-bridge}"
SKILL_FILE="${KUKU_SKILL_FILE:-$HOME/.openclaw/skills/kuku-sensors/SKILL.md}"
BACKUP_DIR="/tmp/kuku-bridge-backup-$(date +%Y%m%d-%H%M%S)"

mkdir -p "$BACKUP_DIR"
for f in health-notify.js sensors.js send.js kuku-robot kuku-fwd kuku-back kuku-left kuku-right kuku-span kuku-stop-motors kuku-us-scan kuku-say kuku-emotion kuku-buzz kuku-center kuku-front kuku-wifiscan kuku-wifi; do
  [ -f "$BRIDGE_DIR/$f" ] && cp "$BRIDGE_DIR/$f" "$BACKUP_DIR/"
done
[ -f "$SKILL_FILE" ] && cp "$SKILL_FILE" "$BACKUP_DIR/"
echo "[DEPLOY] Backups saved in $BACKUP_DIR"

# 1. Install unified sensors.js and kuku-robot
cp "$SCRIPT_DIR/sensors.js" "$BRIDGE_DIR/sensors.js"
cp "$SCRIPT_DIR/kuku-robot" "$BRIDGE_DIR/kuku-robot"
chmod 0755 "$BRIDGE_DIR/sensors.js" "$BRIDGE_DIR/kuku-robot"

# 2. Generate thin, zero-hardcoding movement & utility wrappers
declare -A ROBOT_WRAPPERS=(
  [kuku-fwd]="fwd"
  [kuku-back]="back"
  [kuku-left]="left"
  [kuku-right]="right"
  [kuku-span]="span"
  [kuku-stop-motors]="stop"
  [kuku-us-scan]="scan"
)
for wrap in "${!ROBOT_WRAPPERS[@]}"; do
  act="${ROBOT_WRAPPERS[$wrap]}"
  cat > "$BRIDGE_DIR/$wrap" <<EOF
#!/usr/bin/env bash
set -euo pipefail
exec "\$(dirname "\$(readlink -f "\$0")")/kuku-robot" $act "\$@"
EOF
  chmod 0755 "$BRIDGE_DIR/$wrap"
done

cat > "$BRIDGE_DIR/kuku-say" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")" && exec node sensors.js say "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-say"

cat > "$BRIDGE_DIR/kuku-wifiscan" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")" && exec node sensors.js wifiscan "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-wifiscan"

cat > "$BRIDGE_DIR/kuku-wifi" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")" && exec node sensors.js wifi "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-wifi"

cat > "$BRIDGE_DIR/kuku-emotion" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")" && exec node sensors.js emotion "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-emotion"

cat > "$BRIDGE_DIR/kuku-buzz" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")" && exec node sensors.js buzz "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-buzz"

cat > "$BRIDGE_DIR/kuku-center" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
exec "$(dirname "$(readlink -f "$0")")/kuku-robot" center "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-center"

cat > "$BRIDGE_DIR/kuku-front" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
exec "$(dirname "$(readlink -f "$0")")/kuku-robot" front "$@"
EOF
chmod 0755 "$BRIDGE_DIR/kuku-front"

# Keep send.js compatible for any script calling `node send.js <emotion> [ttl]`
cat > "$BRIDGE_DIR/send.js" <<'EOF'
#!/usr/bin/env node
'use strict';
process.argv.splice(2, 0, 'emotion');
require('./sensors.js');
EOF
chmod 0755 "$BRIDGE_DIR/send.js"

# 3. Update health-notify.js and SKILL.md idempotently
SCRIPT_DIR="$SCRIPT_DIR" BRIDGE_DIR="$BRIDGE_DIR" SKILL_FILE="$SKILL_FILE" python3 - <<'PY'
import os
import re
from pathlib import Path

script_dir = Path(os.environ["SCRIPT_DIR"])
bn = Path(os.environ["BRIDGE_DIR"])
sk = Path(os.environ["SKILL_FILE"])

rt_src = (script_dir / "health-notify-robotText.js").read_text(encoding="utf-8")
m = re.search(r"(function robotText\(j\)\s*\{.*?\n\})", rt_src, flags=re.S)
if not m:
    raise RuntimeError("Could not locate function robotText(j) in health-notify-robotText.js")
robot_text_fn = m.group(1)

hn_path = bn / "health-notify.js"
env_path = bn / ".env"
if hn_path.exists():
    hn = hn_path.read_text(encoding="utf-8")

    # Migrate any legacy inline target/device fallback into .env (if missing) so code stays secret-free
    env_text = env_path.read_text(encoding="utf-8") if env_path.exists() else ""
    m_tgt = re.search(r"KUKU_ALERT_TARGET\s*\|\|\s*'([^']+)'", hn)
    if m_tgt and "KUKU_ALERT_TARGET=" not in env_text:
        env_text = env_text.rstrip() + f"\nKUKU_ALERT_TARGET={m_tgt.group(1)}\n"
        env_path.write_text(env_text, encoding="utf-8")

    if "require('dotenv')" not in hn:
        hn = hn.replace(
            "const fs = require('fs');",
            "const fs = require('fs');\nconst path = require('path');\nrequire('dotenv').config({ path: path.join(__dirname, '.env'), quiet: true });",
            1,
        )

    hn = re.sub(
        r"const DEVICE\s*=\s*[^\n]+;",
        "const DEVICE = (process.env.KUKU_DEVICE_ID || process.env.DEVICE_ID || '').trim();",
        hn,
        count=1,
    )
    hn = re.sub(
        r"const TARGET\s*=\s*[^\n]+;",
        "const TARGET = (process.env.KUKU_ALERT_TARGET || '').trim();",
        hn,
        count=1,
    )
    hn = hn.replace(
        "ir: 'IR proximity receiver (VS1838B)'",
        "ir: 'IR ground/cliff sensor (HW-201 D23)'",
    )

    if "function robotText" in hn:
        hn = re.sub(r"function robotText\(j\)\s*\{.*?\n\}", robot_text_fn, hn, count=1, flags=re.S)
    elif "function readyText(" in hn:
        hn = hn.replace("function readyText(", robot_text_fn + "\n\nfunction readyText(", 1)

    # Give boot events 'ready' (10 min) cooldown instead of 'robot' (8 s)
    hn = hn.replace(
        ": (j.evt === 'scan' ? 'scan' : 'robot');",
        ": (j.evt === 'boot' ? 'ready' : (j.evt === 'scan' ? 'scan' : 'robot'));",
    )

    hn_path.write_text(hn, encoding="utf-8")
    print("[DEPLOY] Updated health-notify.js")

if sk.exists():
    t = sk.read_text(encoding="utf-8")
    old_ir = re.compile(r"## IR proximity sensor \(kuku-ir\).*?(?=\n## |\Z)", flags=re.S)
    new_ir = (
        "## Ground/Cliff IR & Ultrasonic Pan (`kuku-ir`, `kuku-span`, `kuku-us-scan`)\n"
        "- Downward `HW-201` IR sensor on `D23` (`LOW` = ground reflection present, `HIGH` = cliff/open air) + `TCRT5000` cliff sensor on `D28`.\n"
        "- `~/kuku-bridge/kuku-ir status|on|off|react on|off` controls and queries the `D23` ground/cliff sensor (persisted in EEPROM).\n"
        "- 180-degree positional ultrasonic pan servo on L293D shield `SERV_2` (`Mega D9`) with `HY-SRF05` (`D24`/`D26`): use `~/kuku-bridge/kuku-span` or `~/kuku-bridge/kuku-us-scan` to sweep Left/Center/Right and return `{l, c, r}` distances in cm.\n"
        "- Wi-Fi AP scan: `~/kuku-bridge/kuku-wifiscan`.\n"
    )
    if old_ir.search(t):
        t = old_ir.sub(new_ir, t, count=1)
        sk.write_text(t, encoding="utf-8")
        print("[DEPLOY] Updated SKILL.md IR & servo documentation")
PY

systemctl --user restart kuku-health-notify.service || true
systemctl --user is-active kuku-health-notify.service || true
echo "[DEPLOY] Completed successfully."
