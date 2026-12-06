# Kuku Robot — Cloudflare Architecture & Deployment Guide

This directory contains the **serverless Cloudflare extension** for Kuku Mega, providing **100% free, zero-VPS, zero-VPN** remote monitoring and teleoperation alongside or replacing the traditional Linux VPS / OpenClaw setup.

- **Architecture:** Cloudflare Workers (Telegram Webhook & REST API) + Cloudflare Pages (Real-Time HTML5 Radar Dashboard) + an authenticated MQTT broker.

---

## 1. System Topology

```mermaid
flowchart TD
    subgraph KukuHardware["Kuku Robot (Mega 1280 + ESP-01)"]
        ESP["ESP-01 Wi-Fi<br/>TCP :1883"]
        MEGA["Arduino Mega 1280<br/>FW 1.9.0"]
        MEGA <--> ESP
    end

    BROKER(("MQTT Broker<br/>mqtt.example.com<br/>TCP :1883 / WSS :8084"))

    subgraph Cloudflare["Cloudflare Edge"]
        CF_WORKER["Cloudflare Worker<br/>(kuku-controller)<br/>Telegram Bot & REST API"]
        CF_PAGES["Cloudflare Pages<br/>(kuku-dashboard)<br/>Live Radar & D-Pad Web App"]
    end

    subgraph Clients["User Endpoints"]
        TELEGRAM["Telegram App<br/>(Direct chat & slash commands)"]
        BROWSER["Web Browser / Smartphone<br/>(Real-Time Radar & Telemetry)"]
    end

    ESP <-->|"TCP :1883 (kuku/<DEVICE_ID>/#)"| BROKER
    TELEGRAM <-->|"HTTPS Webhook"| CF_WORKER
    CF_WORKER -->|"MQTT over WSS :8084"| BROKER
    BROWSER <-->|"MQTT over WSS :8084"| BROKER
    CF_PAGES -.->|"Serves SPA"| BROWSER
```

---

## 2. Directory Structure

- **`worker/`**: Cloudflare Worker running on edge nodes worldwide:
  - `src/index.js`: Serverless routing for Telegram Webhooks and REST API (`/api/command`, `/api/health`).
  - `src/mqtt.js`: Ultra-lightweight, zero-dependency MQTT 3.1.1 client running over WebSockets (`wss://mqtt.example.com:8084/mqtt`).
  - `src/commands.js`: Unified natural language and slash command parser (identical logic to `vps/kuku-direct-control`).
  - `wrangler.toml`: Cloudflare deployment config.
- **`dashboard/`**: Cloudflare Pages web application:
  - `index.html`: Responsive, standalone dashboard with a $180^\circ$ semi-circular radar canvas (highlighting $45^\circ$ to $135^\circ$ safe sweep), interactive D-Pad, speed slider, LCD face & speech bubble mirror, and live sensor cards.
  - `_headers`: Security and CORS headers for Cloudflare Pages.
- **`deploy_cloudflare.ps1`**: One-click PowerShell deployment script for Windows.
- **`deploy_cloudflare.sh`**: One-click Bash deployment script for Linux/macOS.

---

## 3. Quick Deployment (10 Minutes)

### Step 1: Log in to Cloudflare Wrangler CLI

From your terminal, run:
```bash
npx wrangler login
```
This opens your browser to authenticate with your Cloudflare account.

### Step 2: Deploy Worker & Pages

**On Windows (PowerShell):**
```powershell
cd cloudflare
.\deploy_cloudflare.ps1
```

**On Linux/macOS (Bash):**
```bash
cd cloudflare
bash deploy_cloudflare.sh
```

Wrangler will output:
- **Worker URL:** `https://kuku-controller.<your-subdomain>.workers.dev`
- **Pages URL:** `https://kuku-dashboard.pages.dev`

### Step 3: Set Telegram Bot Secret Token

Store your Telegram Bot Token in Cloudflare's secure encrypted secret storage:
```bash
cd cloudflare/worker
npx wrangler secret put TELEGRAM_BOT_TOKEN
```
When prompted, paste your Telegram Bot Token (from `@BotFather`). Configure the remaining bindings in `.dev.vars.example` the same way. Use separate random values for `COMMAND_TOKEN` and `TELEGRAM_WEBHOOK_SECRET`, and set `TELEGRAM_CHAT_ID` to the authorized operator’s private chat ID.

### Step 4: Register Telegram Webhook

Register your Worker’s HTTPS `/webhook` URL with Telegram’s `setWebhook` API. Pass `TELEGRAM_WEBHOOK_SECRET` as the `secret_token` field.

Telegram will respond with:
```json
{"ok": true, "result": true, "description": "Webhook was set"}
```

---

## 4. REST API Reference

The Cloudflare Worker requires an `Authorization: Bearer <COMMAND_TOKEN>` header for every command. Health is public.

| Endpoint | Method | Description | Example Payload |
| :--- | :--- | :--- | :--- |
| `/api/health` | `GET` | Service & Device health check | *None* |
| `/api/command` | `POST` | Execute manual drive or robot action | `{"action": "fwd", "ms": 1000}` or `{"action": "stop"}` |
| `/api/command` | `POST` | Execute natural language command | `{"text": "robot on"}` or `{"text": "span"}` |
| `/api/command` | `POST` | Raw Kuku protocol command | `{"v": 1, "cmd": "robot", "speed": 255}` |

---

## 5. Security & Zero-Cost Guarantees

1. **Free Tier Limits**:
   - Cloudflare Workers: Up to **100,000 requests/day** for free (more than enough for 24/7 personal robot teleoperation).
   - Cloudflare Pages: **Unlimited** static bandwidth and requests for free.
   - Use a private broker with anonymous access disabled and device-scoped permissions. Keep plain MQTT on the isolated LAN and use TLS for remote clients.
2. **Zero Credentials in Code**:
   - Secrets are managed via `npx wrangler secret put`.
   - Enter broker credentials and the optional Worker command token in dashboard Settings after each reload.

