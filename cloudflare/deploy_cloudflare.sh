#!/usr/bin/env bash
# =====================================================================
# deploy_cloudflare.sh -- Automated Cloudflare Deployment for Kuku
# =====================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "=========================================================="
echo "  Kuku Robot Cloudflare Deployment"
echo "=========================================================="

# 1. Deploy Cloudflare Worker
echo ""
echo "[1/2] Deploying Cloudflare Worker (kuku-controller)..."
cd "$SCRIPT_DIR/worker"
npm ci
npx --no-install wrangler deploy

# 2. Deploy Cloudflare Pages Dashboard
echo ""
echo "[2/2] Deploying Cloudflare Pages Dashboard..."
cd "$SCRIPT_DIR/dashboard"
"$SCRIPT_DIR/worker/node_modules/.bin/wrangler" pages deploy . --project-name=kuku-dashboard

echo ""
echo "=========================================================="
echo "  Cloudflare Deployment Complete!"
echo "  Telegram Webhook Registration:"
echo "  Follow cloudflare/README.md to configure secrets and register the webhook."
echo "=========================================================="

