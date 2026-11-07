#!/usr/bin/env bash
# =====================================================================
# deploy_vps.sh -- Idempotent OpenClaw VPS Updater for Kuku
#
# Updates on the VPS:
#   1. ~/kuku-bridge/health-notify.js  (COOLDOWN + robotText + /event hook)
#   2. ~/kuku-bridge/sensors.js        (full robot mode/action/speed/ms CLI)
#   3. ~/kuku-bridge/kuku-robot        (executable bash wrapper)
#   4. ~/.openclaw/skills/kuku-sensors/SKILL.md
#   5. Restarts user systemd unit `kuku-health-notify.service`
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
[ -f "$BRIDGE_DIR/health-notify.js" ] && cp "$BRIDGE_DIR/health-notify.js" "$BACKUP_DIR/"
[ -f "$BRIDGE_DIR/sensors.js" ]       && cp "$BRIDGE_DIR/sensors.js" "$BACKUP_DIR/"
[ -f "$SKILL_FILE" ]                  && cp "$SKILL_FILE" "$BACKUP_DIR/"
echo "[DEPLOY] Backups saved in $BACKUP_DIR"

cp "$SCRIPT_DIR/kuku-robot" "$BRIDGE_DIR/kuku-robot"
chmod 0755 "$BRIDGE_DIR/kuku-robot"

SCRIPT_DIR="$SCRIPT_DIR" BRIDGE_DIR="$BRIDGE_DIR" SKILL_FILE="$SKILL_FILE" python3 - <<'PY'
import os
import re
from pathlib import Path

script_dir = Path(os.environ["SCRIPT_DIR"])
bn = Path(os.environ["BRIDGE_DIR"])
sk = Path(os.environ["SKILL_FILE"])

# Extract canonical robotText() from health-notify-robotText.js (single source of truth)
rt_src = (script_dir / "health-notify-robotText.js").read_text(encoding="utf-8")
m = re.search(r"(function robotText\(j\)\s*\{.*?\n\})", rt_src, flags=re.S)
if not m:
    raise RuntimeError("Could not locate function robotText(j) in health-notify-robotText.js")
robot_text_fn = m.group(1)

# 1. Update health-notify.js
hn_path = bn / "health-notify.js"
if hn_path.exists():
    hn = hn_path.read_text(encoding="utf-8")
    if "COOLDOWN" in hn and "nav:" not in hn.split("COOLDOWN", 1)[1][:240]:
        hn = re.sub(
            r"const COOLDOWN\s*=\s*\{([^}]+)\};",
            lambda x: f"const COOLDOWN = {{{x.group(1).rstrip().rstrip(',')}, robot: 8e3, nav: 60e3 }};",
            hn,
            count=1,
        )
    if "function robotText" in hn:
        hn = re.sub(r"function robotText\(j\)\s*\{.*?\n\}", robot_text_fn, hn, count=1, flags=re.S)
    elif "function readyText(" in hn:
        hn = hn.replace("function readyText(", robot_text_fn + "\n\nfunction readyText(", 1)

    if "topic.endsWith('/event')" not in hn and 'topic.endsWith("/event")' not in hn:
        event_hook = """    if (topic.endsWith('/event')) {
      let j; try { j = JSON.parse(p); } catch { return; }
      const text = robotText(j);
      if (!text) return;
      log('robot-event', p);
      const cls = (j.evt === 'obstacle' || j.evt === 'cliff') ? 'nav' : 'robot';
      const key = (j.evt === 'on' || j.evt === 'off' || j.evt === 'boot')
        ? `robot:${j.evt}:${j.on}`
        : (j.evt ? `robot:${j.evt}:${j.action || j.cm || ''}` : 'robot:ack');
      notify(key, cls, text);
      return;
    }
    if (!topic.endsWith('/health')) return;"""
        hn = hn.replace("    if (!topic.endsWith('/health')) return;", event_hook, 1)

    hn_path.write_text(hn, encoding="utf-8")
    print("[DEPLOY] Updated health-notify.js")

# 2. Update sensors.js robot subcommand
ss_path = bn / "sensors.js"
if ss_path.exists():
    ss = ss_path.read_text(encoding="utf-8")
    robot_branch = """} else if (mode === 'robot') {
  const args = process.argv.slice(3);
  const a = (args[0] || 'status').toLowerCase();
  let speed, ms;
  for (let i = 1; i < args.length; i++) {
    if (args[i] === 'speed' && args[i + 1] != null) speed = Number(args[++i]);
    else if (args[i] === 'ms' && args[i + 1] != null) ms = Number(args[++i]);
  }
  if (a === 'on' || a === 'auto') payload = { v: 1, id, cmd: 'robot', on: true, mode: 'auto' };
  else if (a === 'off') payload = { v: 1, id, cmd: 'robot', on: false, mode: 'off' };
  else if (a === 'manual') payload = { v: 1, id, cmd: 'robot', mode: 'manual' };
  else if (a === 'status') payload = { v: 1, id, cmd: 'robot' };
  else if (['fwd', 'back', 'left', 'right', 'stop', 'scan', 'span'].includes(a)) {
    payload = { v: 1, id, cmd: 'robot', mode: 'manual', action: a };
    if (speed != null && !Number.isNaN(speed)) payload.speed = Math.max(0, Math.min(255, speed | 0));
    if (ms != null && !Number.isNaN(ms)) payload.ms = Math.max(0, Math.min(60000, ms | 0));
  } else {
    console.error('usage: kuku-robot on|off|auto|manual|status|fwd|back|left|right|stop|scan|span [speed N] [ms N]');
    process.exit(1);
  }
}"""
    if "mode === 'robot'" in ss:
        ss = re.sub(
            r"\}\s*else if\s*\(mode === 'robot'\)\s*\{.*?\n\}",
            robot_branch,
            ss,
            count=1,
            flags=re.S,
        )
    else:
        ss = ss.replace(
            "} else { console.error('usage:",
            robot_branch + " else { console.error('usage:",
            1,
        )
    ss_path.write_text(ss, encoding="utf-8")
    print("[DEPLOY] Updated sensors.js")

# 3. Update OpenClaw kuku-sensors SKILL.md
if sk.exists():
    t = sk.read_text(encoding="utf-8")
    if "fwd|back|left|right" not in t:
        t += (
            "\n\n## Robot chassis (`kuku-robot`)\n\n"
            "```bash\n"
            "~/kuku-bridge/kuku-robot on|off|auto|manual|status|fwd|back|left|right|stop|scan|span [speed N] [ms N]\n"
            "```\n\n"
            "- Supports autonomous obstacle/cliff navigation (`on`/`auto`), manual timed bursts (`fwd`, `back`, `left`, `right`), `stop`, and ultrasonic pan (`scan`, `span`).\n"
            "- `kuku-health-notify.service` posts concise Telegram status lines automatically; do not duplicate them.\n"
        )
        sk.write_text(t, encoding="utf-8")
        print("[DEPLOY] Updated SKILL.md")
PY

systemctl --user restart kuku-health-notify.service || true
systemctl --user is-active kuku-health-notify.service || true
echo "[DEPLOY] Completed successfully."

