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
for f in health-notify.js alert-notify.js kuku-brain.js sensors.js send.js kuku-robot kuku-fwd kuku-back kuku-left kuku-right kuku-span kuku-stop-motors kuku-us-scan kuku-say kuku-emotion kuku-buzz kuku-center kuku-front kuku-wifiscan kuku-wifi; do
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

# 3. Update health-notify.js, alert-notify.js, kuku-brain.js, and SKILL.md idempotently
SCRIPT_DIR="$SCRIPT_DIR" BRIDGE_DIR="$BRIDGE_DIR" SKILL_FILE="$SKILL_FILE" python3 - <<'PY'
import os
import re
from pathlib import Path

script_dir = Path(os.environ["SCRIPT_DIR"])
bn = Path(os.environ["BRIDGE_DIR"])
sk = Path(os.environ["SKILL_FILE"])
env_path = bn / ".env"

def ensure_env_and_bind(src: str, extra_bindings: dict[str, str] | None = None) -> str:
    """Migrate any inline target literal into .env and ensure dotenv-backed config without hardcoded IDs."""
    env_text = env_path.read_text(encoding="utf-8") if env_path.exists() else ""
    m_tgt = re.search(r"KUKU_ALERT_TARGET\s*\|\|\s*'([^']+)'", src)
    if m_tgt and "KUKU_ALERT_TARGET=" not in env_text:
        env_text = env_text.rstrip() + f"\nKUKU_ALERT_TARGET={m_tgt.group(1)}\n"
        env_path.write_text(env_text, encoding="utf-8")

    if "require('dotenv')" not in src:
        if "const path = require('path');" in src:
            src = src.replace(
                "const path = require('path');",
                "const path = require('path');\nrequire('dotenv').config({ path: path.join(__dirname, '.env'), quiet: true });",
                1,
            )
        else:
            src = src.replace(
                "const fs = require('fs');",
                "const fs = require('fs');\nconst path = require('path');\nrequire('dotenv').config({ path: path.join(__dirname, '.env'), quiet: true });",
                1,
            )

    bindings = {
        "DEVICE": "const DEVICE = (process.env.KUKU_DEVICE_ID || process.env.DEVICE_ID || '').trim();",
        "TARGET": "const TARGET = (process.env.KUKU_ALERT_TARGET || '').trim();",
        **(extra_bindings or {}),
    }
    for var, replacement in bindings.items():
        src = re.sub(rf"const {var}\s*=\s*[^\n]+;", replacement, src, count=1)
    return src

rt_src = (script_dir / "health-notify-robotText.js").read_text(encoding="utf-8")
m = re.search(r"(function robotText\(j\)\s*\{.*?\n\})", rt_src, flags=re.S)
if not m:
    raise RuntimeError("Could not locate function robotText(j) in health-notify-robotText.js")
robot_text_fn = m.group(1)

hn_path = bn / "health-notify.js"
if hn_path.exists():
    hn = ensure_env_and_bind(hn_path.read_text(encoding="utf-8"))
    hn = hn.replace(
        "ir: 'IR proximity receiver (VS1838B)'",
        "ir: 'IR ground/cliff sensor (HW-201 D23)'",
    )

    if "function robotText" in hn:
        hn = re.sub(r"function robotText\(j\)\s*\{.*?\n\}", robot_text_fn, hn, count=1, flags=re.S)
    elif "function readyText(" in hn:
        hn = hn.replace("function readyText(", robot_text_fn + "\n\nfunction readyText(", 1)

    hn = hn.replace(
        ": (j.evt === 'scan' ? 'scan' : 'robot');",
        ": (j.evt === 'boot' ? 'ready' : (j.evt === 'scan' ? 'scan' : 'robot'));",
    )

    # Deduplicate bridge repeats for 60s and ignore identical stale ready/reconnected replays
    hn = hn.replace(
        "let lastSeen = Date.now(), offlineNotified = false, lwtAt = 0;",
        "let lastSeen = Date.now(), offlineNotified = false, lwtAt = 0, lastReadySig = '';",
        1,
    )
    hn = hn.replace("< 30e3)", "< 60e3)").replace("> 60e3)", "> 120e3)")
    hn = hn.replace(
        "if (/\"offline\"/.test(p)) { lwtAt = now; log('LWT offline'); } else lwtAt = 0;",
        "if (/\"offline\"/.test(p)) { lwtAt = now; lastReadySig = ''; log('LWT offline'); } else lwtAt = 0;",
        1,
    )
    hn = hn.replace(
        "if (j.type === 'ready' || j.type === 'reconnected') { lwtAt = 0; notify(j.type, j.type, readyText(j)); }",
        "if (j.type === 'ready' || j.type === 'reconnected') { lwtAt = 0; const sig = JSON.stringify([j.type, j.fw, j.rst, j.joinMs, j.up, j.ram, j.rc]); if (sig === lastReadySig) { log('suppressed (stale replay)', j.type); return; } lastReadySig = sig; notify(j.type, j.type, readyText(j)); }",
        1,
    )
    hn = hn.replace(
        "offlineNotified = true;",
        "offlineNotified = true;\n      lastReadySig = '';",
        1,
    )

    hn_path.write_text(hn, encoding="utf-8")
    print("[DEPLOY] Updated health-notify.js")

an_path = bn / "alert-notify.js"
if an_path.exists():
    an = ensure_env_and_bind(an_path.read_text(encoding="utf-8"))
    an_path.write_text(an, encoding="utf-8")
    print("[DEPLOY] Updated alert-notify.js")

kb_path = bn / "kuku-brain.js"
if kb_path.exists():
    kb = kb_path.read_text(encoding="utf-8")
    kb = kb.replace(
        "const st = { tempC: null, lightPct: null, face: 'neutral', dark: false, mods: null, lastThought: 0, busy: false };",
        "const st = { tempC: null, lightPct: null, face: 'neutral', dark: false, mods: null, lastThought: 0, busy: false, lastReadySig: '' };",
        1,
    )
    kb = kb.replace("< 20000) return;", "< 60000) return;").replace("> 60000) recent.delete", "> 120000) recent.delete")
    kb = kb.replace(
        "if (topic === 'health') { if (j.mod) st.mods = j.mod; if (j.type === 'ready') setTimeout(() => think('Kuku just booted up'), 8000); return; }",
        "if (topic === 'health') { if (j.mod) st.mods = j.mod; if (j.type === 'ready') { const sig = JSON.stringify([j.fw, j.rst, j.joinMs, j.up, j.ram, j.rc]); if (sig !== st.lastReadySig) { st.lastReadySig = sig; setTimeout(() => think('Kuku just booted up'), 8000); } } return; }",
        1,
    )
    kb_path.write_text(kb, encoding="utf-8")
    print("[DEPLOY] Updated kuku-brain.js")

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

for unit in kuku-health-notify.service kuku-alert-notify.service kuku-brain.service; do
  systemctl --user restart "$unit" || true
  echo "[DEPLOY] $unit: $(systemctl --user is-active "$unit" || echo unknown)"
done
echo "[DEPLOY] Completed successfully."
