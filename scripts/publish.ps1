# Publishes the current working tree to the configured GitHub remote.
#
#   ./scripts/publish.ps1                          # commit everything + push
#   ./scripts/publish.ps1 -Message "fix: ..."     # custom commit message
#   ./scripts/publish.ps1 -InstallGit             # try winget install first
#   $env:GITHUB_TOKEN = "ghp_..." ; ./scripts/publish.ps1   # non-interactive auth
#
# The token (when present) is only used for the push URL; it is never written
# into .git/config.
param(
    [string]$Message = "",
    [string]$Branch = "main",
    [string]$Remote = "origin",
    [switch]$InstallGit,
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$repoRoot = Resolve-Path (Join-Path (Split-Path -Parent $MyInvocation.MyCommand.Path) "..")

function Find-Git {
    $command = Get-Command git -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }

    foreach ($candidate in @(
            "C:\Program Files\Git\cmd\git.exe",
            "C:\Program Files (x86)\Git\cmd\git.exe",
            "$env:LOCALAPPDATA\Programs\Git\cmd\git.exe")) {
        if (Test-Path $candidate) { return $candidate }
    }
    return $null
}

$git = Find-Git
if (-not $git) {
    if ($InstallGit) {
        $winget = Get-Command winget -ErrorAction SilentlyContinue
        if (-not $winget) {
            throw "Git is missing and winget is unavailable. Install Git manually: https://git-scm.com/download/win"
        }
        Write-Host "Installing Git via winget..." -ForegroundColor Cyan
        & winget install --id Git.Git -e --silent --accept-source-agreements --accept-package-agreements
        $env:Path = [System.Environment]::GetEnvironmentVariable("Path", "Machine") + ";" +
                    [System.Environment]::GetEnvironmentVariable("Path", "User")
        $git = Find-Git
    }
    if (-not $git) {
        Write-Host ""
        Write-Host "Git is not installed. Do one of these, then re-run this script:" -ForegroundColor Yellow
        Write-Host "  1) ./scripts/publish.ps1 -InstallGit" -ForegroundColor Yellow
        Write-Host "  2) winget install --id Git.Git -e --silent" -ForegroundColor Yellow
        Write-Host "  3) install GitHub Desktop and click Publish" -ForegroundColor Yellow
        Write-Host ""
        exit 1
    }
}

Write-Host "git: $git" -ForegroundColor DarkGray

Push-Location $repoRoot
try {
    $remoteUrl = & $git remote get-url $Remote 2>$null
    if (-not $remoteUrl) {
        throw "Remote '$Remote' is not configured. Run: git remote add $Remote https://github.com/<user>/<repo>.git"
    }
    Write-Host "remote: $remoteUrl" -ForegroundColor DarkGray

    & $git rev-parse --is-inside-work-tree | Out-Null

    # Make sure the branch exists locally; the remote may not have it yet.
    $currentBranch = (& $git rev-parse --abbrev-ref HEAD).Trim()
    if ($currentBranch -ne $Branch -and -not $Force) {
        throw "Current branch is '$currentBranch', expected '$Branch'. Use -Branch '$currentBranch' or -Force."
    }

    $status = & $git status --porcelain
    if (-not $status) {
        Write-Host "Nothing to commit; pushing existing commits." -ForegroundColor DarkGray
    } else {
        Write-Host "Staging changes:" -ForegroundColor Cyan
        $status | ForEach-Object { Write-Host "  $_" }
        & $git add -A

        if (-not $Message) {
            $Message = "chore: sync chest_sorter work tree"
        }
        & $git commit -m $Message
        if ($LASTEXITCODE -ne 0) {
            throw "git commit failed (exit $LASTEXITCODE)"
        }
    }

    $token = $env:GITHUB_TOKEN
    $pushTarget = if ($token -and $remoteUrl -match "^https://github\.com/(.+)$") {
        "https://x-access-token:$token@github.com/$($Matches[1])"
    } else {
        $Remote
    }

    Write-Host "Pushing to $Remote/$Branch ..." -ForegroundColor Cyan
    & $git push $pushTarget "HEAD:refs/heads/$Branch"
    if ($LASTEXITCODE -ne 0) {
        Write-Host ""
        Write-Host "Push failed (exit $LASTEXITCODE). Common causes:" -ForegroundColor Yellow
        Write-Host "  - no credentials: run 'git config --global credential.helper manager' and try again," -ForegroundColor Yellow
        Write-Host "    or set `$env:GITHUB_TOKEN to a PAT with 'repo' scope" -ForegroundColor Yellow
        Write-Host "  - the repository does not exist yet: create it empty on GitHub first" -ForegroundColor Yellow
        Write-Host "  - this machine cannot reach github.com (proxy/firewall): test with 'curl -I https://github.com'" -ForegroundColor Yellow
        exit 1
    }

    Write-Host "Done: pushed to $Remote/$Branch" -ForegroundColor Green
}
finally {
    Pop-Location
}
