$ports = Get-PnpDevice -Class Ports -PresentOnly -Status OK
foreach ($p in $ports) {
    Write-Host ($p.FriendlyName + "   <" + ($p.InstanceId -replace '\\','\') + ">")
}
