# Installs Nubols on Windows. In PowerShell:
#
#   irm https://nubols.com/install.ps1 | iex
#
# Nubols is a Linux program, so on Windows it runs inside WSL. This script
# runs the regular Linux installer (install.sh) in your WSL distribution and
# adds a `nubols` command to Windows that starts it there, in the folder you
# run it from. It changes nothing outside WSL except that command and your
# user PATH, and never needs administrator rights.
#
# Settings (environment variables, since `iex` takes no arguments):
#   NUBOLS_WSL_DISTRO     WSL distribution to use (default: your default one)
#   NUBOLS_INSTALL_SCRIPT install.sh to run (default: https://nubols.com/install.sh)
#   NUBOLS_INSTALL_BASE   release hosting passed to install.sh --base-url (tests)
#   NUBOLS_INSTALL_PREFIX Linux install prefix (default: ~/.local in WSL; tests)
#   NUBOLS_BIN_DIR        folder for nubols.cmd (default: %LOCALAPPDATA%\Nubols\bin)

& {
    $ErrorActionPreference = 'Stop'
    function Stop-Install([string]$message) {
        Write-Host $message -ForegroundColor Red
        throw 'Nubols was not installed.'
    }

    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) {
        Stop-Install "Nubols runs in WSL, which is not installed. Run 'wsl --install', restart Windows, then run this command again."
    }

    # WSL prints UTF-16 unless asked for UTF-8.
    $env:WSL_UTF8 = '1'
    $listing = @(& wsl.exe --list --verbose 2>$null | ForEach-Object { "$_".Trim([char]0, ' ') } | Where-Object { $_ })
    $distros = @($listing | Select-Object -Skip 1 | ForEach-Object { ($_ -replace '^\*\s*', '') -split '\s+' | Select-Object -First 1 })
    if ($distros.Count -eq 0) {
        Stop-Install "WSL has no Linux distribution yet. Run 'wsl --install -d Ubuntu', finish its setup, then run this command again."
    }
    $distro = $env:NUBOLS_WSL_DISTRO
    if (-not $distro) {
        $default = $listing | Where-Object { $_ -like '`**' } | Select-Object -First 1
        $distro = if ($default) { (($default -replace '^\*\s*', '') -split '\s+')[0] } else { $distros[0] }
    }
    if ($distros -notcontains $distro) {
        Stop-Install "WSL has no distribution named '$distro'. Installed: $($distros -join ', ')."
    }
    # Nubols Desktop keeps its own distribution; the command line gets yours.
    if ($distro -in @('Nubols', 'Nebula')) {
        Stop-Install "'$distro' belongs to Nubols Desktop. Set NUBOLS_WSL_DISTRO to another distribution (installed: $($distros -join ', '))."
    }

    $script = if ($env:NUBOLS_INSTALL_SCRIPT) { $env:NUBOLS_INSTALL_SCRIPT } else { 'https://nubols.com/install.sh' }
    $arguments = ''
    if ($env:NUBOLS_INSTALL_BASE) { $arguments += " --base-url '$($env:NUBOLS_INSTALL_BASE)'" }
    if ($env:NUBOLS_INSTALL_PREFIX) { $arguments += " --prefix '$($env:NUBOLS_INSTALL_PREFIX)'" }
    Write-Host "Installing Nubols in WSL ($distro)..."
    $command = "command -v curl >/dev/null 2>&1 || { echo 'Install curl in $distro first (for example: sudo apt install curl).' >&2; exit 1; }; " +
               "curl -fsSL '$script' | sh -s -- $arguments"
    & wsl.exe -d $distro -e sh -c $command
    if ($LASTEXITCODE -ne 0) { Stop-Install 'The installer inside WSL failed; see its message above.' }

    $linuxHome = (& wsl.exe -d $distro -e sh -c 'printf %s "$HOME"' | Out-String).Trim()
    if (-not $linuxHome) { Stop-Install "Could not find your home folder in $distro." }
    $prefix = if ($env:NUBOLS_INSTALL_PREFIX) { $env:NUBOLS_INSTALL_PREFIX } else { "$linuxHome/.local" }
    $binary = "$prefix/bin/nubols"
    & wsl.exe -d $distro -e test -x $binary
    if ($LASTEXITCODE -ne 0) { Stop-Install "The installer finished, but $binary is missing." }

    # A Windows command that runs the Linux one in the current folder.
    $bin = if ($env:NUBOLS_BIN_DIR) { $env:NUBOLS_BIN_DIR } else { Join-Path $env:LOCALAPPDATA 'Nubols\bin' }
    New-Item -ItemType Directory -Force -Path $bin | Out-Null
    # wsl.exe takes the distribution name unquoted; names never contain spaces.
    $shim = "@echo off`r`nwsl.exe -d $distro --cd `"%CD%`" --exec `"$binary`" %*`r`n"
    [System.IO.File]::WriteAllText((Join-Path $bin 'nubols.cmd'), $shim, [System.Text.Encoding]::ASCII)

    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $entries = @(if ($userPath) { $userPath -split ';' | Where-Object { $_ } })
    if ($entries -notcontains $bin) {
        [Environment]::SetEnvironmentVariable('Path', (($entries + $bin) -join ';'), 'User')
    }
    if (($env:Path -split ';') -notcontains $bin) { $env:Path = "$env:Path;$bin" }

    Write-Host ''
    Write-Host 'Nubols is installed. Run: nubols' -ForegroundColor Green
    Write-Host "It runs in WSL ($distro), in the folder you start it from. New terminals find it automatically."
}
