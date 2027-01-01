@echo off
rem pc_helper.bat - tells an espidf_ble_keyboard what Bluetooth can't: where the cursor
rem really is, the monitors, the volume, the app in front, CPU and memory. Set the values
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
$Clicks   = $false                                             # $true lets pc_click: click on this PC; so could anyone with the key
$Stats    = 0                                                  # seconds between readings of CPU load and free memory (pc_cpu, pc_mem_free), 2 or more, such as 5; 0 sends neither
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
  [DllImport("kernel32.dll")] static extern bool GetSystemTimes(out long idle, out long kernel, out long user);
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
  // How busy all cores were since the last call, 0-100, or -1 on the first one.
  static long idle0, all0;
  public static int Cpu() {
    long idle, kernel, user;
    if (!GetSystemTimes(out idle, out kernel, out user)) return -1;
    long all = kernel + user, di = idle - idle0, da = all - all0;   // kernel has the idle time in it
    bool first = all0 == 0;
    idle0 = idle; all0 = all;
    if (first || da <= 0) return -1;
    return (int) Math.Round(Math.Max(0.0, Math.Min(100.0, 100.0 * (da - di) / da)));
  }
  [StructLayout(LayoutKind.Sequential)] struct MEMORY { public uint Size; public uint Used; public ulong A, B, C, D, E, F, G; }
  [DllImport("kernel32.dll")] static extern bool GlobalMemoryStatusEx(ref MEMORY m);
  // How much of the memory is free, 0-100: what Task Manager's % in use leaves.
  public static int MemFree() {
    MEMORY m = new MEMORY();
    m.Size = (uint) Marshal.SizeOf(typeof(MEMORY));
    return GlobalMemoryStatusEx(ref m) && m.Used <= 100 ? 100 - (int) m.Used : -1;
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

# pc_click: a click posted to the window at a spot as window messages. No mouse
# event, so the cursor stays put, and the window stays where it is in the stack.
# Only with $Clicks on.
if ($Clicks) {
  Add-Type @"
using System;
using System.Collections.Concurrent;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

public static class BlekbClick {
  [StructLayout(LayoutKind.Sequential)] struct POINT { public int X; public int Y; }
  [StructLayout(LayoutKind.Sequential)] struct RECT { public int L; public int T; public int R; public int B; }
  delegate bool EnumProc(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern IntPtr WindowFromPoint(POINT p);
  [DllImport("user32.dll")] static extern IntPtr ChildWindowFromPointEx(IntPtr h, POINT p, uint f);
  [DllImport("user32.dll")] static extern bool ScreenToClient(IntPtr h, ref POINT p);
  [DllImport("user32.dll", SetLastError = true)] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr l);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern IntPtr GetWindowDpiAwarenessContext(IntPtr h);
  [DllImport("user32.dll")] static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] static extern bool PhysicalToLogicalPointForPerMonitorDPI(IntPtr h, ref POINT p);
  [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out int v, int n);

  // "<click>|<did>|<what>" for each click done, for Step to answer.
  public static readonly ConcurrentQueue<string> Done = new ConcurrentQueue<string>();
  public static void Start(long click, int x, int y, string app, bool look) {
    Thread t = new Thread(() => {
      string r;
      try { r = Run(x, y, app, look); } catch { r = "failed|"; }
      Done.Enqueue(click + "|" + r);
    });
    t.IsBackground = true;
    t.Start();
  }
  static string App(IntPtr h) {
    uint pid;
    GetWindowThreadProcessId(h, out pid);
    try { return Process.GetProcessById((int) pid).ProcessName.ToLowerInvariant(); } catch { return ""; }
  }
  // "vlc Qt5QWindowIcon": the app and the window's class, never its title, in
  // the characters the keyboard takes, at most 48.
  static string Describe(IntPtr h) {
    StringBuilder c = new StringBuilder(128);
    GetClassName(h, c, 128);
    StringBuilder b = new StringBuilder();
    foreach (char ch in App(h) + " " + c) {
      if (b.Length >= 48) break;
      if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
          ch == ' ' || ch == '.' || ch == '_' || ch == '-') b.Append(ch);
    }
    return b.ToString().Trim();
  }
  // The window a click at the spot reaches: the one on top there, or with an app
  // named, that app's top window there even when another covers it, then its
  // deepest child at the spot.
  static IntPtr Target(int x, int y, string app) {
    POINT p; p.X = x; p.Y = y;
    if (app.Length == 0) return WindowFromPoint(p);
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, l) => {
      RECT r; int cloaked;
      if (!IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h, out r)) return true;
      if (x < r.L || x >= r.R || y < r.T || y >= r.B) return true;
      if (DwmGetWindowAttribute(h, 14, out cloaked, 4) == 0 && cloaked != 0) return true;   // on another desktop
      if (App(h) != app) return true;
      found = h;
      return false;
    }, IntPtr.Zero);
    for (int i = 0; found != IntPtr.Zero && i < 16; i++) {
      POINT c = p;
      ScreenToClient(found, ref c);
      IntPtr k = ChildWindowFromPointEx(found, c, 7);   // skip invisible, disabled, transparent
      if (k == IntPtr.Zero || k == found) break;
      found = k;
    }
    return found;
  }
  static string Run(int x, int y, string app, bool look) {
    IntPtr h = Target(x, y, app);
    if (h == IntPtr.Zero) return "none|" + (app.Length == 0 ? "" : "no " + app + " window there");
    string what = Describe(h);
    if (look) return "can-click|" + what;
    // The spot as the window itself counts it: its client area, in its own DPI.
    POINT c; c.X = x; c.Y = y;
    IntPtr old = IntPtr.Zero;
    bool dpi = false;
    try {
      PhysicalToLogicalPointForPerMonitorDPI(h, ref c);
      old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(h));
      dpi = true;
    } catch { }   // before Windows 10 1607: as it is
    ScreenToClient(h, ref c);
    if (dpi) SetThreadDpiAwarenessContext(old);
    IntPtr at = (IntPtr) ((c.Y << 16) | (c.X & 0xFFFF));
    // A window run as administrator turns this away: the click would be lost.
    if (!PostMessage(h, 0x200, IntPtr.Zero, at)) return "failed|" + what;   // WM_MOUSEMOVE
    Thread.Sleep(10);
    PostMessage(h, 0x201, (IntPtr) 1, at);   // WM_LBUTTONDOWN, MK_LBUTTON
    Thread.Sleep(30);
    PostMessage(h, 0x202, IntPtr.Zero, at);  // WM_LBUTTONUP
    return "clicked|" + what;
  }
}
"@
}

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
# q is how long the cursor has been still, k the keyboard's mark it answers, and
# $cpu and $mem how busy the CPU is and how much memory is free, -1 for no reading.
function Get-Body([int[]]$cur, [bool]$full, [string]$mon, [int[]]$audio, [string]$app, [long]$q = 0, [string]$k = '', [int]$cpu = -1, [int]$mem = -1) {
  $b = "v=1;s=$Slot;n=$(Next-Counter);c=$($cur[0]),$($cur[1]);q=$([Math]::Min($q, 86400000))"
  if ($k) { $b += ";k=$k" }
  if ($full) {
    $b += ";m=$mon"
    if ($audio[0] -ge 0) { $b += ";vol=$($audio[0]);mute=$($audio[1])" }
    if ($app) { $b += ";app=$app" }
    if ($cpu -ge 0) { $b += ";cpu=$cpu" }
    if ($mem -ge 0) { $b += ";mem=$mem" }
    if ($Clicks) { $b += ';pr=1' }
  }
  return $b
}
# A click from the keyboard (pc_click:): signed with the key, echoing one of this
# helper's own counters from the last 15 s, and newer than the last click taken,
# so a recorded one can't be played back. It arrives on the socket connected to
# the keyboard, as everything else the helper hears does.
$script:pressN = [long]0; $script:pressR = [long]0
function Take-Press([string]$got) {
  if (-not $Clicks -or $script:paused) { return }
  if ($got -notmatch '^(p=1;n=(\d{1,18});r=(\d{1,10});x=(-?\d{1,5});y=(-?\d{1,5});w=(click|look)(?:;a=([a-z0-9._-]{1,32}))?);h=([0-9a-f]{32})$') { return }
  $body = $Matches[1]; $n = [long]$Matches[2]; $r = [long]$Matches[3]; $x = [int]$Matches[4]; $y = [int]$Matches[5]
  $look = $Matches[6] -eq 'look'; $app = [string]$Matches[7]; $h = $Matches[8]
  $mac = $hmac.ComputeHash([Text.Encoding]::ASCII.GetBytes($body))
  $d = 0
  for ($i = 0; $i -lt 16; $i++) { $d = $d -bor ($mac[$i] -bxor [Convert]::ToByte($h.Substring($i * 2, 2), 16)) }
  if ($d -ne 0) { return }   # every byte compared, so how long it took says nothing
  if ($n -gt $script:n -or $n -lt $script:n - 15000) { return }
  if ($n -lt $script:pressN -or ($n -eq $script:pressN -and $r -le $script:pressR)) { return }
  $script:pressN = $n; $script:pressR = $r
  if ($console) { Write-Host "Click $r at $x,$y$(if ($app) { " in $app" })$(if ($look) { ', a look only' })" -ForegroundColor Cyan }
  [BlekbClick]::Start($r, $x, $y, $app, $look)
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
$script:cpu = -1; $script:mem = -1; $script:statsAt = 0
if ($Stats -gt 0) { [void][BlekbPc]::Cpu() }   # the first load is counted from here
$script:seen = @(0, 0); $script:movedAt = 0
# The cursor now, and when it last moved: what q= says.
function Read-Cursor([long]$t) {
  $c = [BlekbPc]::Cursor()
  if ($c[0] -ne $script:seen[0] -or $c[1] -ne $script:seen[1]) { $script:seen = $c; $script:movedAt = $t }
  return $c
}
# Ticks every 50 ms: up to 20 readings a second while the cursor moves, which
# is all the Position Finder and a goto's correction need. Faster cost Wi-Fi
# time the keyboard's Bluetooth shares the radio with.
function Tick-Ms { 50 }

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
    elseif ($got.StartsWith('p=1;')) { Take-Press $got }
  }
  # What each click did, answered as it finishes: r= names the click.
  $done = $null
  while ($Clicks -and [BlekbClick]::Done.TryDequeue([ref]$done)) {
    $p = $done.Split([char]'|', 3)
    $c = Read-Cursor $t
    Send-Body ((Get-Body $c $false '' @(-1, -1) '' ($t - $script:movedAt)) + ";r=$($p[0]);did=$($p[1]);what=$($p[2])")
  }
  # Every reading first, so a datagram they change carries all of them.
  $full = $false
  if ($t - $script:monAt -ge 5000) { $script:monAt = $t; $m = Get-Monitors; if ($m -ne $script:mon) { $script:mon = $m; $full = $true } }
  if ($t - $script:appAt -ge 300) { $script:appAt = $t; $a = Get-AppName; if ($a -ne $script:app) { $script:app = $a; $full = $true } }
  if ($t - $script:audioAt -ge 500) {
    $script:audioAt = $t; $v = [BlekbAudio]::Read()
    if ($v[0] -ne $script:audio[0] -or $v[1] -ne $script:audio[1]) { $script:audio = $v; $full = $true }
  }
  # These change nearly every time, so they never cause a datagram: they go with the
  # full one sent every 2 s.
  if ($Stats -gt 0 -and $t - $script:statsAt -ge 1000 * [Math]::Max(2, $Stats)) {
    $script:statsAt = $t; $script:cpu = [BlekbPc]::Cpu(); $script:mem = [BlekbPc]::MemFree()
  }
  if ($t - $script:fullAt -ge 2000) { $full = $true }
  $c = Read-Cursor $t
  $moved = $c[0] -ne $script:cur[0] -or $c[1] -ne $script:cur[1]
  if ($full -or ($moved -and $t - $script:curSentAt -ge 50)) {
    $script:cur = $c; $script:curSentAt = $t
    if ($full) { $script:fullAt = $t }
    Send-Body (Get-Body $c $full $script:mon $script:audio $script:app ($t - $script:movedAt) '' $script:cpu $script:mem)
  }
}

if ($console) {
  Write-Host "Sending to ${Keyboard}:$Port as host slot $Slot$(if ($Clicks) { ', clicks on' }). Ctrl+C to stop." -ForegroundColor Cyan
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
      'ok'     { "Keyboard answering, host slot $Slot$(if ($Clicks) { ', clicks on' })" }
      default  { "No answer from ${Keyboard}: check address, key and port" }
    }
    $tip = 'BLE keyboard PC Helper: ' + $statusItem.Text
    $tray.Text = $tip.Substring(0, [Math]::Min(63, $tip.Length))
  }
})
$timer.Start()
[System.Windows.Forms.Application]::Run()
$tray.Dispose()
