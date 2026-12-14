@echo off
rem pc_helper.bat - tells an espidf_ble_keyboard what Bluetooth can't: where the cursor
rem really is, the monitor layout, the volume and the app in front. Set the four values
rem under Settings, then double-click it: it runs as a tray icon. To start it with
rem Windows, put a shortcut to it in the Startup folder (Win+R, shell:startup).
rem Troubleshooting: "set BLEKB_CONSOLE=1" first, then run it in a console to see what
rem it sends. See the README, "PC Helper".
set "BLEKB_SELF=%~f0" & if defined BLEKB_CONSOLE goto console
start "" powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -Command "iex (((Get-Content -LiteralPath $env:BLEKB_SELF) | Select-Object -Skip 13) -join [Environment]::NewLine)"
exit /b
:console
powershell -NoProfile -ExecutionPolicy Bypass -Command "iex (((Get-Content -LiteralPath $env:BLEKB_SELF) | Select-Object -Skip 13) -join [Environment]::NewLine)"
exit /b
# -- Settings ------------------------------------------------------------------
$Keyboard = '192.168.1.35'                                     # the keyboard's IP address, or its name.local
$Port     = 6123                                               # pc_helper: port: in its YAML
$Key      = 'paste-the-key-from-the-yaml'                      # pc_helper: key: in its YAML
$Slot     = 0                                                  # this PC's host slot, counting from 0 as hosts: does
# ------------------------------------------------------------------------------

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

public static class BlekbPc {
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] static extern bool GetCursorPos(out POINT p);
  [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  public struct POINT { public int X; public int Y; }
  public static int[] Cursor() { POINT p; GetCursorPos(out p); return new int[] { p.X, p.Y }; }
  // The process behind the window in front: "chrome", "vlc". Never its title.
  public static string App() {
    IntPtr h = GetForegroundWindow();
    if (h == IntPtr.Zero) return "";
    uint pid;
    GetWindowThreadProcessId(h, out pid);
    try { return Process.GetProcessById((int) pid).ProcessName; } catch { return ""; }
  }
}

// Core Audio: the default playback device's master volume and mute.
[Guid("5CDF2C82-841E-4546-9722-0CF74078229A"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IBlekbEndpointVolume {
  int RegisterControlChangeNotify(IntPtr p); int UnregisterControlChangeNotify(IntPtr p);
  int GetChannelCount(out int n); int SetMasterVolumeLevel(float f, Guid g);
  int SetMasterVolumeLevelScalar(float f, Guid g); int GetMasterVolumeLevel(out float f);
  int GetMasterVolumeLevelScalar(out float f);
  int SetChannelVolumeLevel(uint c, float f, Guid g); int SetChannelVolumeLevelScalar(uint c, float f, Guid g);
  int GetChannelVolumeLevel(uint c, out float f); int GetChannelVolumeLevelScalar(uint c, out float f);
  int SetMute([MarshalAs(UnmanagedType.Bool)] bool m, Guid g); int GetMute(out bool m);
}
[Guid("D666063F-1587-4E43-81F1-B948E807363F"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IBlekbDevice { int Activate(ref Guid id, int ctx, IntPtr p, out IBlekbEndpointVolume v); }
[Guid("A95664D2-9614-4F35-A746-DE8DB63617E6"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IBlekbEnumerator { int EnumAudioEndpoints(int f, int s, out IntPtr d); int GetDefaultAudioEndpoint(int f, int r, out IBlekbDevice d); }
[ComImport, Guid("BCDE0395-E52F-467C-8E3D-C4579291692E")] class BlekbEnumeratorClass { }

public static class BlekbAudio {
  static IBlekbEndpointVolume Endpoint() {
    IBlekbEnumerator e = (IBlekbEnumerator) new BlekbEnumeratorClass();
    IBlekbDevice d;
    Marshal.ThrowExceptionForHR(e.GetDefaultAudioEndpoint(0, 1, out d));
    IBlekbEndpointVolume v;
    Guid id = typeof(IBlekbEndpointVolume).GUID;
    Marshal.ThrowExceptionForHR(d.Activate(ref id, 23, IntPtr.Zero, out v));
    return v;
  }
  // { volume 0-100, mute 0/1 }, or { -1, -1 } with no playback device.
  public static int[] Read() {
    try {
      IBlekbEndpointVolume v = Endpoint();
      float level; bool mute;
      Marshal.ThrowExceptionForHR(v.GetMasterVolumeLevelScalar(out level));
      Marshal.ThrowExceptionForHR(v.GetMute(out mute));
      return new int[] { (int) Math.Round(level * 100), mute ? 1 : 0 };
    } catch { return new int[] { -1, -1 }; }
  }
}
"@
# Physical pixels on every monitor, as the cursor really moves. Only system-aware,
# Windows scales a monitor set to another display scale and shifts its neighbours.
try { $dpiOk = [BlekbPc]::SetProcessDpiAwarenessContext([IntPtr](-4)) } catch { $dpiOk = $false }
if (-not $dpiOk) { [void][BlekbPc]::SetProcessDPIAware() }   # Windows 10 before 1703

# -- What is sent --
$hmac = New-Object System.Security.Cryptography.HMACSHA256 (, [Text.Encoding]::ASCII.GetBytes($Key))
$script:n = [long]0
function Next-Counter {
  # Milliseconds since 1970, and always more than the last: the keyboard turns a
  # datagram away unless its counter beats the one before. 64-bit throughout.
  $script:n = [Math]::Max([long]($script:n + 1), [long][DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds())
  return $script:n
}
function Sign-Body([string]$body) {
  $mac = $hmac.ComputeHash([Text.Encoding]::ASCII.GetBytes($body))
  return $body + ';h=' + (-join ($mac[0..15] | ForEach-Object { $_.ToString('x2') }))
}
function Get-Monitors {
  ([System.Windows.Forms.Screen]::AllScreens | Select-Object -First 6 | ForEach-Object {
    '{0},{1},{2},{3},{4}' -f $_.Bounds.X, $_.Bounds.Y, $_.Bounds.Width, $_.Bounds.Height, [int]$_.Primary
  }) -join '|'
}
function Get-AppName {
  $a = ([BlekbPc]::App()).ToLowerInvariant() -replace '[^a-z0-9._-]', ''
  if ($a.Length -gt 32) { $a = $a.Substring(0, 32) }
  return $a
}
# The datagram's text before its signature. $full adds everything but the cursor;
# q is how long the cursor has been still, and k the keyboard's mark it answers.
function Get-Body([int[]]$cur, [bool]$full, [string]$mon, [int[]]$audio, [string]$app, [long]$q = 0, [string]$k = '') {
  $b = "v=1;s=$Slot;n=$(Next-Counter);c=$($cur[0]),$($cur[1]);q=$([Math]::Min($q, 86400000))"
  if ($k) { $b += ";k=$k" }
  if ($full) {
    $b += ";m=$mon"
    if ($audio[0] -ge 0) { $b += ";vol=$($audio[0]);mute=$($audio[1])" }
    if ($app) { $b += ";app=$app" }
  }
  return $b
}
if ($env:BLEKB_NO_RUN) { return }   # the tests load the functions above and stop here
if ($Key -eq 'paste-the-key-from-the-yaml') {   # the placeholder: a key everyone has
  $msg = "Set `$Key at the top of pc_helper.bat to the key under pc_helper: in the keyboard's YAML."
  if ($env:BLEKB_CONSOLE) { Write-Host $msg -ForegroundColor Yellow } else { [void][System.Windows.Forms.MessageBox]::Show($msg, 'PC Helper') }
  exit
}

# -- Running --
$mutex = New-Object System.Threading.Mutex($false, "Local\blekb_pc_helper_$Slot")
if (-not $mutex.WaitOne(0)) { exit }   # already running for this slot
$console = [bool]$env:BLEKB_CONSOLE
$limit = [double]($env:BLEKB_SECONDS)   # the tests' time limit; 0 runs until Exit
$sw = [Diagnostics.Stopwatch]::StartNew()
$udp = New-Object System.Net.Sockets.UdpClient
# Without this a keyboard that isn't listening yet makes Windows fail the next receive.
try { [void]$udp.Client.IOControl(-1744830452, [byte[]](0, 0, 0, 0), $null) } catch {}
$script:ready = $false; $script:resolveAt = -10000; $script:ackAt = -100000; $script:paused = $false
$script:cur = @(0, 0); $script:curSentAt = 0; $script:fullAt = -100000
$script:mon = ''; $script:monAt = -100000; $script:app = ''; $script:appAt = -100000
$script:audio = @(-1, -1); $script:audioAt = -100000
$script:seen = @(0, 0); $script:movedAt = 0
# The cursor now, and when it last moved: what q= says.
function Read-Cursor([long]$t) {
  $c = [BlekbPc]::Cursor()
  if ($c[0] -ne $script:seen[0] -or $c[1] -ne $script:seen[1]) { $script:seen = $c; $script:movedAt = $t }
  return $c
}
# Ticks every 15 ms while the cursor moves, so a goto learns quickly where it
# stopped, and every 50 ms once it has been still for a second.
function Tick-Ms { if ($sw.ElapsedMilliseconds - $script:movedAt -lt 1000) { 15 } else { 50 } }

function Send-Body([string]$body) {
  if ($script:paused -or -not $script:ready) { return }
  $msg = Sign-Body $body
  $bytes = [Text.Encoding]::ASCII.GetBytes($msg)
  try { [void]$udp.Send($bytes, $bytes.Length) } catch {}
  if ($console) { Write-Host $msg }
}
function Step {
  $t = $sw.ElapsedMilliseconds
  if (-not $script:ready -and $t - $script:resolveAt -ge 10000) {
    $script:resolveAt = $t
    try { $udp.Connect($Keyboard, $Port); $script:ready = $true } catch { if ($console) { Write-Host "Can't find $Keyboard" } }
  }
  while ($script:ready -and $udp.Available -gt 0) {
    $ep = New-Object Net.IPEndPoint([Net.IPAddress]::Any, 0)
    try { $got = [Text.Encoding]::ASCII.GetString($udp.Receive([ref]$ep)) } catch { break }
    if ($got.StartsWith('ok ')) { $script:ackAt = $t }
    elseif ($got -match '^m (\d{1,10})$') {
      # The keyboard asks where the cursor is now: a goto waiting to see it land.
      $c = Read-Cursor $t
      $script:cur = $c; $script:curSentAt = $t
      Send-Body (Get-Body $c $false '' @(-1, -1) '' ($t - $script:movedAt) $Matches[1])
    }
  }
  # Every reading first, so a datagram they change carries all of them.
  $full = $false
  if ($t - $script:monAt -ge 5000) { $script:monAt = $t; $m = Get-Monitors; if ($m -ne $script:mon) { $script:mon = $m; $full = $true } }
  if ($t - $script:appAt -ge 300) { $script:appAt = $t; $a = Get-AppName; if ($a -ne $script:app) { $script:app = $a; $full = $true } }
  if ($t - $script:audioAt -ge 500) {
    $script:audioAt = $t; $v = [BlekbAudio]::Read()
    if ($v[0] -ne $script:audio[0] -or $v[1] -ne $script:audio[1]) { $script:audio = $v; $full = $true }
  }
  if ($t - $script:fullAt -ge 2000) { $full = $true }
  $c = Read-Cursor $t
  $moved = $c[0] -ne $script:cur[0] -or $c[1] -ne $script:cur[1]
  if ($full -or ($moved -and $t - $script:curSentAt -ge 10)) {
    $script:cur = $c; $script:curSentAt = $t
    if ($full) { $script:fullAt = $t }
    Send-Body (Get-Body $c $full $script:mon $script:audio $script:app ($t - $script:movedAt))
  }
}

if ($console) {
  Write-Host "Sending to ${Keyboard}:$Port as host slot $Slot. Ctrl+C to stop." -ForegroundColor Cyan
  while ($limit -le 0 -or $sw.Elapsed.TotalSeconds -lt $limit) { Step; Start-Sleep -Milliseconds (Tick-Ms) }
  exit
}

# -- The tray icon --
function New-Dot([System.Drawing.Color]$color) {
  $bmp = New-Object System.Drawing.Bitmap 16, 16
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'
  $g.FillEllipse((New-Object System.Drawing.SolidBrush $color), 2, 2, 12, 12)
  $g.Dispose()
  return [System.Drawing.Icon]::FromHandle($bmp.GetHicon())
}
$icons = @{ ok = New-Dot ([System.Drawing.Color]::SeaGreen); none = New-Dot ([System.Drawing.Color]::DarkOrange); paused = New-Dot ([System.Drawing.Color]::Gray) }
$tray = New-Object System.Windows.Forms.NotifyIcon
$menu = New-Object System.Windows.Forms.ContextMenuStrip
$statusItem = $menu.Items.Add('Starting')
$statusItem.Enabled = $false
[void]$menu.Items.Add('-')
$pauseItem = $menu.Items.Add('Pause')
$pauseItem.add_Click({ $script:paused = -not $script:paused; $pauseItem.Text = $(if ($script:paused) { 'Resume' } else { 'Pause' }) })
$pageItem = $menu.Items.Add('Open the keyboard''s page')
$pageItem.add_Click({ Start-Process "http://$Keyboard/ble_keyboard" })
$exitItem = $menu.Items.Add('Exit')
$exitItem.add_Click({ $tray.Visible = $false; [System.Windows.Forms.Application]::Exit() })
$tray.ContextMenuStrip = $menu
$tray.Icon = $icons.none
$tray.Visible = $true
$script:shown = ''
$timer = New-Object System.Windows.Forms.Timer
$timer.Interval = 50
$timer.add_Tick({
  try { Step } catch {}
  $ms = Tick-Ms; if ($timer.Interval -ne $ms) { $timer.Interval = $ms }
  $t = $sw.ElapsedMilliseconds
  $state = if ($script:paused) { 'paused' } elseif ($t - $script:ackAt -lt 5000) { 'ok' } else { 'none' }
  if ($state -ne $script:shown) {
    $script:shown = $state
    $tray.Icon = $icons[$state]
    $statusItem.Text = switch ($state) {
      'paused' { 'Paused' }
      'ok'     { "Keyboard answering, host slot $Slot" }
      default  { "No answer from ${Keyboard}: check address, key and port" }
    }
    $tip = 'BLE keyboard PC Helper: ' + $statusItem.Text
    $tray.Text = $tip.Substring(0, [Math]::Min(63, $tip.Length))
  }
})
$timer.Start()
[System.Windows.Forms.Application]::Run()
$tray.Dispose()
