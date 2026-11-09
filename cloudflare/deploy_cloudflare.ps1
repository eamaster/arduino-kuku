# =====================================================================
# deploy_cloudflare.ps1 -- Automated Cloudflare Deployment for Kuku
# Account: d92e17543a3dbfe6969c9bbe14eb6c1d
# =====================================================================

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  Kuku Robot Cloudflare Deployment (Account: d92e17543a3dbfe6969c9bbe14eb6c1d)" -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan

# 1. Deploy Cloudflare Worker (Telegram Bot & REST API)
Write-Host "`n[1/2] Deploying Cloudflare Worker (kuku-controller)..." -ForegroundColor Yellow
Set-Location -Path "$ScriptDir\worker"

# Check if wrangler is available
try {
    npx wrangler deploy
    Write-Host "[OK] Cloudflare Worker deployed successfully!" -ForegroundColor Green
} catch {
    Write-Host "[ERROR] Failed to deploy Worker. Ensure you ran 'npx wrangler login' first." -ForegroundColor Red
    exit 1
}

# 2. Deploy Cloudflare Pages Dashboard
Write-Host "`n[2/2] Deploying Cloudflare Pages Dashboard..." -ForegroundColor Yellow
Set-Location -Path "$ScriptDir\dashboard"

try {
    npx wrangler pages deploy . --project-name=kuku-dashboard
    Write-Host "[OK] Cloudflare Pages Dashboard deployed successfully!" -ForegroundColor Green
} catch {
    Write-Host "[ERROR] Failed to deploy Pages dashboard." -ForegroundColor Red
    exit 1
}

Write-Host "`n==========================================================" -ForegroundColor Cyan
Write-Host "  Cloudflare Deployment Complete!" -ForegroundColor Green
Write-Host "  Telegram Webhook Setup:" -ForegroundColor Yellow
Write-Host "  https://api.telegram.org/bot<YOUR_BOT_TOKEN>/setWebhook?url=https://kuku-controller.<your-subdomain>.workers.dev" -ForegroundColor White
Write-Host "==========================================================" -ForegroundColor Cyan

