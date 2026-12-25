# Windows PowerShell 5.1 / PowerShell 7. No token or chat data is saved.
$ErrorActionPreference = 'Stop'
$secret = Read-Host 'Bot token (hidden)' -AsSecureString
try {
    $token = [System.Net.NetworkCredential]::new('', $secret).Password.Trim()
    if ($token -notmatch '^[0-9]+:[A-Za-z0-9_-]+$') {throw 'Invalid token'}
    $base = "https://api.telegram.org/bot$token"
    $bot = Invoke-RestMethod -Method Post -Uri "$base/getMe" -TimeoutSec 15
    $phrase = 'vong-' + [guid]::NewGuid().ToString('N').Substring(0,10)
    Write-Host "Send this exact text in a PRIVATE chat to @$($bot.result.username): $phrase"
    [void](Read-Host 'Press Enter after sending')
    $updates = Invoke-RestMethod -Method Post -Uri "$base/getUpdates" -TimeoutSec 15
    $found = @($updates.result | Where-Object {
        $_.message.chat.type -eq 'private' -and $_.message.text -ceq $phrase
    })
    if ($found.Count -eq 1) {
        Write-Host "CHAT_ID = $($found[0].message.chat.id)"
    } else {
        Write-Host 'No unique match. Run again and send the new text to the bot in private.'
    }
} catch {
    Write-Host 'Telegram error. Check the token, Internet connection and webhook settings.'
} finally {
    $secret.Dispose()
    Remove-Variable token,base,secret,updates,found -ErrorAction SilentlyContinue
}
