#!/usr/bin/env bash
# =====================================================================
# deploy_cloudflare.sh -- Automated Cloudflare Deployment for Kuku
# Account: d92e17543a3dbfe6969c9bbe14eb6c1d
# =====================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "=========================================================="
echo "  Kuku Robot Cloudflare Deployment"
echo "  Account: d92e17543a3dbfe6969c9bbe14eb6c1d"
echo "=========================================================="

# 1. Deploy Cloudflare Worker
echo ""
echo "[1/2] Deploying Cloudflare Worker (kuku-controller)..."
cd "$SCRIPT_DIR/worker"
npx wrangler deploy

# 2. Deploy Cloudflare Pages Dashboard
echo ""
echo "[2/2] Deploying Cloudflare Pages Dashboard..."
cd "$SCRIPT_DIR/dashboard"
npx wrangler pages deploy . --project-name=kuku-dashboard

echo ""
echo "=========================================================="
echo "  Cloudflare Deployment Complete!"
echo "  Telegram Webhook Registration:"
echo "  curl -X POST 'https://api.telegram.org/bot<TOKEN>/setWebhook?url=https://kuku-controller.<your-subdomain>.workers.dev'"
echo "=========================================================="

