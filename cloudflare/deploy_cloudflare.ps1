# =====================================================================
# deploy_cloudflare.ps1 -- Automated Cloudflare Deployment for Kuku
# =====================================================================

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path

Write-Host "==========================================================" -ForegroundColor Cyan
Write-Host "  Kuku Robot Cloudflare Deployment" -ForegroundColor Cyan
Write-Host "==========================================================" -ForegroundColor Cyan

# 1. Deploy Cloudflare Worker (Telegram Bot & REST API)
Write-Host "`n[1/2] Deploying Cloudflare Worker (kuku-controller)..." -ForegroundColor Yellow
Set-Location -Path "$ScriptDir\worker"

# Check if wrangler is available
try {
    npm ci
    if ($LASTEXITCODE -ne 0) { throw "Dependency installation failed" }
    npx --no-install wrangler deploy
    if ($LASTEXITCODE -ne 0) { throw "Wrangler failed" }
    Write-Host "[OK] Cloudflare Worker deployed successfully!" -ForegroundColor Green
} catch {
    Write-Host "[ERROR] Failed to deploy Worker. Ensure you ran 'npx wrangler login' first." -ForegroundColor Red
    exit 1
}

# 2. Deploy Cloudflare Pages Dashboard
Write-Host "`n[2/2] Deploying Cloudflare Pages Dashboard..." -ForegroundColor Yellow
Set-Location -Path "$ScriptDir\dashboard"

try {
    & "$ScriptDir\worker\node_modules\.bin\wrangler.cmd" pages deploy . --project-name=kuku-dashboard
    if ($LASTEXITCODE -ne 0) { throw "Wrangler failed" }
    Write-Host "[OK] Cloudflare Pages Dashboard deployed successfully!" -ForegroundColor Green
} catch {
    Write-Host "[ERROR] Failed to deploy Pages dashboard." -ForegroundColor Red
    exit 1
}

Write-Host "`n==========================================================" -ForegroundColor Cyan
Write-Host "  Cloudflare Deployment Complete!" -ForegroundColor Green
Write-Host "  Telegram Webhook Setup:" -ForegroundColor Yellow
Write-Host "  Follow cloudflare/README.md to configure secrets and register the webhook." -ForegroundColor White
Write-Host "==========================================================" -ForegroundColor Cyan

