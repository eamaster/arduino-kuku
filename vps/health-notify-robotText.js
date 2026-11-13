// Canonical robotText(j) formatter for ~/kuku-bridge/health-notify.js on OpenClaw VPS.
// Converts KukuMega `cmd:"robot"` events on `kuku/<DEVICE_ID>/event` into concise
// rate-limited Telegram notifications (or returns null for silent/CLI-only events).

function robotText(j) {
  if (!j) return null;
  if (j.cmd === 'wifi') {
    if (j.evt === 'connected') return `📶 Wi-Fi switched & saved: ${j.ssid || '?'}`;
    if (j.evt === 'fallback') return `⚠️ Wi-Fi switch failed — reverted to ${j.ssid || '?'}`;
    return null;
  }
  if (j.cmd !== 'robot' || j.status) return null;
  if (j.evt === 'boot') {
    const servoStr = String(j.servo || '');
    const motorsOk = !j.motors || j.motors === 'pwm_ok' || j.motors === 'ok';
    const servoOk = servoStr.startsWith('pulse_ok') || servoStr === 'ok';
    const fw = j.fw || '?';
    if (servoOk && motorsOk) {
      return `✅ Boot OK fw=${fw} motors=${j.motors || '?'} servo=${servoStr || '?'}`;
    }
    return `❌ Boot FAIL fw=${fw} motors=${j.motors || '?'} servo=${servoStr || '?'}`;
  }
  if (j.evt === 'on' || (j.ok && j.on === true && !j.evt && (j.mode === 'auto' || !j.mode))) {
    return '✅ Robot ON (auto)';
  }
  if (j.evt === 'off' || (j.ok && j.on === false && !j.evt && (j.mode === 'off' || !j.mode))) {
    return '⏹ Robot OFF';
  }
  if (j.evt === 'manual' || j.mode === 'manual') {
    const a = j.action || 'ready';
    if (a === 'scan' || a === 'span') return null;
    if (a === 'ready' || !j.action) return '🕹️ Manual: ready';
    return `🕹️ Manual: ${a}`;
  }
  if (j.evt === 'cliff') {
    return '⚠️ Cliff hold (desk/open-air)';
  }
  if (j.evt === 'obstacle') {
    return `🧱 Obstacle ~${j.cm != null ? j.cm : '?'}cm — scanning`;
  }
  // Suppress high-frequency / CLI-only events (scan, drive, turn, reverse, status ACKs)
  return null;
}

module.exports = { robotText };
