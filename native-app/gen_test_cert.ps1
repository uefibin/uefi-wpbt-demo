$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path

$cert = New-SelfSignedCertificate -Type CodeSigningCert `
    -Subject "CN=OVMF WPBT Test Signer" `
    -KeyAlgorithm RSA `
    -KeyLength 2048 `
    -HashAlgorithm SHA256 `
    -CertStoreLocation "Cert:\CurrentUser\My" `
    -NotAfter (Get-Date).AddYears(5)

$pwd = ConvertTo-SecureString -String "wpbt1234" -Force -AsPlainText
Export-PfxCertificate -Cert $cert -FilePath (Join-Path $dir "WpbtTestCert.pfx") -Password $pwd | Out-Null
Export-Certificate -Cert $cert -FilePath (Join-Path $dir "WpbtTestCert.cer") | Out-Null
Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)"

Write-Host "Generated WpbtTestCert.pfx and WpbtTestCert.cer in $dir"
