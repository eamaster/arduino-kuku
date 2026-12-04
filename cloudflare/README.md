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

### Configure the controller and Telegram

From `cloudflare/worker`, use `npx wrangler secret put NAME` for each binding listed in `.dev.vars.example`. Use separate randomly generated values for `COMMAND_TOKEN` and `TELEGRAM_WEBHOOK_SECRET`. Set `TELEGRAM_CHAT_ID` to the numeric ID of the private Telegram user authorized to operate the robot. Register the HTTPS Worker URL ending in `/webhook` with Telegram’s `setWebhook` API, passing the same webhook secret in its `secret_token` field.

Set `MQTT_WSS_URL` to your authenticated broker’s WSS endpoint. Disable anonymous access on the broker, and restrict each account to the device topics and publish/subscribe operations it needs. On the ESP’s isolated LAN, configure the private broker address and credentials in `KukuMega/secrets.h`. Keep plain MQTT inside that network. Remote clients use TLS.

Open Settings in the dashboard and enter the device ID, broker URL and MQTT credentials. For REST fallback also enter the HTTPS Worker URL and command token. Credentials must be re-entered after reloading the page.

## 4. REST API Reference

The Cloudflare Worker requires an `Authorization: Bearer <COMMAND_TOKEN>` header for every command. Health is public.

| Endpoint | Method | Description | Example Payload |
| :--- | :--- | :--- | :--- |
| `/api/health` | `GET` | Service & Device health check | *None* |
| `/api/command` | `POST` | Execute manual drive or robot action | `{"action": "fwd", "ms": 1000}` or `{"action": "stop"}` |
| `/api/command` | `POST` | Execute natural language command | `{"text": "robot on"}` or `{"text": "span"}` |
| `/api/command` | `POST` | Raw Kuku protocol command | `{"v": 1, "cmd": "robot", "speed": 255}` |

---
