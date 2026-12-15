param([switch]$SelfTest)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName WindowsBase, PresentationCore, PresentationFramework

function Read-UtcTime($value) {
    if ($value -isnot [string] -or $value -cnotmatch '^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d{1,7})?Z$') {
        throw 'timestamp'
    }
    [DateTimeOffset]::Parse($value, [Globalization.CultureInfo]::InvariantCulture,
        [Globalization.DateTimeStyles]::AssumeUniversal).ToUniversalTime()
}

function Read-Window($value) {
    if ($null -eq $value -or @($value.PSObject.Properties).Count -ne 2) { throw 'window' }
    $count = $value.count
    if (($count -isnot [int] -and $count -isnot [long]) -or $count -lt 0 -or $count -gt 9007199254740991L -or
        $value.complete -isnot [bool]) { throw 'count' }
    [pscustomobject]@{ Count = [long]$count; Complete = $value.complete }
}

function Read-Activity([string]$json, [DateTimeOffset]$now) {
    if ([string]::IsNullOrWhiteSpace($json) -or $json.Length -gt 4096 -or !$json.TrimStart().StartsWith('{')) { throw 'snapshot' }
    $value = ConvertFrom-Json -InputObject $json
    if ($null -eq $value -or @($value.PSObject.Properties).Count -ne 4 -or $value.schemaVersion -isnot [int] -or
        $value.schemaVersion -ne 1 -or @($value.windows.PSObject.Properties).Count -ne 2) { throw 'schema' }
    $sampled = Read-UtcTime $value.sampledAt
    $since = Read-UtcTime $value.recordingSince
    if ($sampled -gt $now.AddSeconds(30) -or $since -gt $sampled) { throw 'time order' }
    $short = Read-Window $value.windows.minutes15
    $day = Read-Window $value.windows.hours24
    if ($short.Count -gt $day.Count -or ($short.Complete -and ($sampled - $since).TotalMinutes -lt 15) -or
        ($day.Complete -and (($sampled - $since).TotalHours -lt 24 -or !$short.Complete))) { throw 'coverage' }
    [pscustomobject]@{ Sampled = $sampled; Since = $since; Short = $short; Day = $day }
}

function Get-SampleState($sample, [DateTimeOffset]$now, [string]$failure) {
    if ($failure) {
        if ($sample) { return 'old' }
        return 'missing'
    }
    if (!$sample) { return 'pending' }
    if (($now - $sample.Sampled).TotalSeconds -gt 90) { return 'old' }
    if (!$sample.Short.Complete -or !$sample.Day.Complete) { return 'partial' }
    'current'
}

function New-Viewer {
    [xml]$layout = @'
<Window xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
        xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
        Title="Lume · 账号活跃统计" Width="670" SizeToContent="Height" MinWidth="590"
        ResizeMode="CanMinimize" WindowStartupLocation="CenterScreen" FontFamily="Microsoft YaHei UI"
        Background="#F2F5F8" Foreground="#172C3D" UseLayoutRounding="True">
  <StackPanel Margin="28">
    <DockPanel LastChildFill="True">
      <Button x:Name="RefreshButton" DockPanel.Dock="Right" Padding="16,9" VerticalAlignment="Center"
              Content="立即刷新" AutomationProperties.Name="立即刷新" />
      <StackPanel>
        <TextBlock Text="账号活跃统计" FontSize="26" FontWeight="SemiBold" />
        <TextBlock Text="Lume Windows 客户端 · 按账号去重" FontSize="13" Margin="0,6,0,0" Foreground="#4C6270" />
      </StackPanel>
    </DockPanel>
    <Border Background="#E6EEF3" CornerRadius="6" Padding="12,9" Margin="0,18,0,14">
      <TextBlock x:Name="StatusText" Text="正在读取最新数据…" TextWrapping="Wrap"
                 FontSize="14" AutomationProperties.LiveSetting="Polite" />
    </Border>
    <Grid>
      <Grid.ColumnDefinitions><ColumnDefinition/><ColumnDefinition Width="12"/><ColumnDefinition/></Grid.ColumnDefinitions>
      <Border Grid.Column="0" Background="White" CornerRadius="9" Padding="17,15">
        <StackPanel>
          <TextBlock Text="最近 15 分钟" FontSize="15" FontWeight="SemiBold"/>
          <TextBlock x:Name="Count15" Text="—" FontSize="34" FontWeight="SemiBold" Margin="0,6,0,3"/>
          <TextBlock x:Name="Coverage15" Text="等待读取" FontSize="13" Foreground="#4C6270" TextWrapping="Wrap"/>
        </StackPanel>
      </Border>
      <Border Grid.Column="2" Background="White" CornerRadius="9" Padding="17,15">
        <StackPanel>
          <TextBlock Text="最近 24 小时" FontSize="15" FontWeight="SemiBold"/>
          <TextBlock x:Name="Count24" Text="—" FontSize="34" FontWeight="SemiBold" Margin="0,6,0,3"/>
          <TextBlock x:Name="Coverage24" Text="等待读取" FontSize="13" Foreground="#4C6270" TextWrapping="Wrap"/>
        </StackPanel>
      </Border>
    </Grid>
    <TextBlock x:Name="SampleText" Text="服务器采样：—" FontSize="13" Margin="0,17,0,4"/>
    <TextBlock x:Name="SinceText" Text="连续采集自：—" FontSize="13"/>
    <TextBlock Text="统计已登录客户端的近期活动，不等于同时在线或注册人数。页面约每 30 秒刷新。" Margin="0,14,0,0"
               FontSize="12" Foreground="#4C6270" TextWrapping="Wrap"/>
  </StackPanel>
</Window>
'@
    $reader = New-Object System.Xml.XmlNodeReader $layout
    try { [Windows.Markup.XamlReader]::Load($reader) }
    finally { $reader.Close() }
}

function Assert-Viewer([bool]$pass, [string]$name) {
    if (!$pass) { throw ('SelfTest: ' + $name) }
}

function Invoke-SelfTest {
    $now = [DateTimeOffset]::new(2026, 12, 12, 10, 0, 0, [TimeSpan]::Zero)
    $warmJson = '{"schemaVersion":1,"sampledAt":"2026-12-12T10:00:00.123Z","recordingSince":"2026-12-12T09:40:00.000Z","windows":{"minutes15":{"count":9,"complete":true},"hours24":{"count":18,"complete":false}}}'
    $liveJson = $warmJson.Replace('2026-12-12T09:40:00.000Z','2026-12-11T09:40:00.000Z').Replace('"complete":false','"complete":true')
    $warm = Read-Activity $warmJson $now
    $live = Read-Activity $liveJson $now
    Assert-Viewer ($warm.Short.Count -eq 9 -and $warm.Day.Count -eq 18) 'valid aggregate'
    Assert-Viewer ((Get-SampleState $warm $now '') -eq 'partial') 'warm-up'
    Assert-Viewer ((Get-SampleState $live $now '') -eq 'current') 'fresh'
    Assert-Viewer ((Get-SampleState $live $now.AddSeconds(92) '') -eq 'old') 'old sample'
    Assert-Viewer ((Get-SampleState $live $now 'ssh failed') -eq 'old') 'failed fetch with last good'
    Assert-Viewer ((Get-SampleState $null $now 'missing') -eq 'missing') 'missing is not zero'
    foreach ($invalid in @(
        $liveJson.Replace('"count":9','"count":true'),
        $liveJson.Replace('"count":9','"count":19'),
        $liveJson.Replace('"count":18','"count":-1'),
        $liveJson.Replace('2026-12-12T10:00:00.123Z','2026-12-12T11:00:00.123Z'),
        $warmJson.Replace('"complete":false','"complete":true'),
        '{}'
    )) {
        $rejected = $false
        try { $null = Read-Activity $invalid $now } catch { $rejected = $true }
        Assert-Viewer $rejected 'reject invalid sample'
    }
    $testWindow = New-Viewer
    Assert-Viewer (($testWindow.FindName('Count15')).Text -eq '—' -and
        ($testWindow.FindName('Count24')).Text -eq '—') 'launch view placeholders'
    $testWindow.Close()
    'Account activity viewer schema, stale handling, and WPF markup passed.'
}

if ($SelfTest) {
    Invoke-SelfTest
    return
}

function Format-LocalTime([DateTimeOffset]$time) {
    $time.ToLocalTime().ToString('yyyy-MM-dd HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture)
}

$window = New-Viewer
$statusLabel = $window.FindName('StatusText')
$refreshButton = $window.FindName('RefreshButton')
$ssh = Join-Path $env:SystemRoot 'System32\OpenSSH\ssh.exe'
$key = Join-Path $env:USERPROFILE '.ssh\lume-single-device-20260917'
$session = @{
    Last = $null; Failure = ''; Job = $null
    Next = [DateTimeOffset]::MinValue
}

function Update-Viewer {
    $last = $session.Last
    if ($last) {
        $window.FindName('Count15').Text = $last.Short.Count.ToString('N0')
        $window.FindName('Count24').Text = $last.Day.Count.ToString('N0')
        $window.FindName('Coverage15').Text = if ($last.Short.Complete) { '窗口覆盖完整' } else { '窗口尚未覆盖完整 · 已观测' }
        $window.FindName('Coverage24').Text = if ($last.Day.Complete) { '窗口覆盖完整' } else { '窗口尚未覆盖完整 · 已观测' }
        $window.FindName('SampleText').Text = '服务器采样：' + (Format-LocalTime $last.Sampled) + '（本机时区）'
        $window.FindName('SinceText').Text = '连续采集自：' + (Format-LocalTime $last.Since) + '（本机时区）'
    }
    $refreshButton.IsEnabled = !$session.Job
    $state = Get-SampleState $last ([DateTimeOffset]::UtcNow) $session.Failure
    $statusLabel.Text = switch ($state) {
        'missing' { $session.Failure }
        'old' {
            if ($session.Failure) { '显示上次数据，可能已过期。' + $session.Failure }
            else { '服务器样本已超过 90 秒，显示上次数据。' }
        }
        'pending' { '正在读取最新数据…' }
        'partial' { '数据已读取。未覆盖完整的时段只显示已观测的账号。' }
        default { '数据已更新。' }
    }
    if ($session.Job -and $state -ne 'pending') { $statusLabel.Text += ' 正在刷新…' }
}

function Start-Fetch {
    if ($session.Job) { return }
    $session.Next = [DateTimeOffset]::UtcNow.AddSeconds(30)
    if (!(Test-Path -LiteralPath $ssh -PathType Leaf)) { $session.Failure = '本机未安装 Windows OpenSSH 客户端。'; return }
    if (!(Test-Path -LiteralPath $key -PathType Leaf)) { $session.Failure = '未找到管理员已配置的 SSH 密钥。'; return }
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $ssh
    # Do not apply ambient SSH config or accept an unverified host key.
    $info.Arguments = '-F NUL -n -T -o BatchMode=yes -o StrictHostKeyChecking=yes -o IdentitiesOnly=yes ' +
        '-o ConnectTimeout=5 -o ConnectionAttempts=1 -i "' + $key + '" root@119.45.170.56 ' +
        '"cat -- /opt/lume-account-web/data/activity-v1.json"'
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $proc = $null
    try {
        $proc = [Diagnostics.Process]::Start($info)
        $session.Job = @{
            Process = $proc
            Output = $proc.StandardOutput.ReadToEndAsync()
            Error = $proc.StandardError.ReadToEndAsync()
            Watch = [Diagnostics.Stopwatch]::StartNew()
        }
    } catch {
        if ($proc) { try { if (!$proc.HasExited) { $proc.Kill() } } catch {}; $proc.Dispose() }
        $session.Failure = '未能启动 SSH 读取。'
    }
}

function Stop-Fetch {
    if (!$session.Job) { return }
    $proc = $session.Job.Process
    $session.Job = $null
    try { if (!$proc.HasExited) { $proc.Kill() } } catch {}
    $proc.Dispose()
}

function Complete-Fetch {
    $job = $session.Job
    if (!$job) { return }
    if ($job.Watch.Elapsed.TotalSeconds -gt 12) {
        $session.Failure = '读取超时，将自动重试。'
        Stop-Fetch
        return
    }
    if (!$job.Process.HasExited -or !$job.Output.IsCompleted -or !$job.Error.IsCompleted) { return }
    try {
        if ($job.Process.ExitCode -ne 0) {
            $session.Failure = '暂时读不到统计，请确认 SSH 连接和服务端采集已启用。'
            return
        }
        $now = [DateTimeOffset]::UtcNow
        $reply = Read-Activity ($job.Output.GetAwaiter().GetResult()) $now
        if ($session.Last -and $reply.Sampled -lt $session.Last.Sampled) { throw 'old reply' }
        $session.Last = $reply
        $session.Failure = ''
    } catch {
        $session.Failure = '收到的统计数据无法校验，将自动重试。'
    } finally { Stop-Fetch }
}

$timer = New-Object Windows.Threading.DispatcherTimer
$timer.Interval = [TimeSpan]::FromMilliseconds(400)
$timer.add_Tick({
    Complete-Fetch
    if (!$session.Job -and [DateTimeOffset]::UtcNow -ge $session.Next) { Start-Fetch }
    Update-Viewer
})
$refreshButton.add_Click({ Start-Fetch; Update-Viewer })
$window.add_Loaded({ Start-Fetch; Update-Viewer; $timer.Start() })
$window.add_Closed({ $timer.Stop(); Stop-Fetch })
$null = $window.ShowDialog()
