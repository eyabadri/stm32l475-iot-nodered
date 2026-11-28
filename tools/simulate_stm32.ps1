# simulate_stm32.ps1 - Simule la carte STM32L475 (Projet RL, 3GE)
# Auteurs : Eya Badri, Sabrine Masmoudi, Sarra Mihoub
#
# Publie des valeurs fictives sur les 3 topics MQTT de la carte, une fois
# par seconde, pour tester la chaine Mosquitto -> Node-RED -> SQLite sans
# la carte.
#
# Usage :
#   powershell -ExecutionPolicy Bypass -File simulate_stm32.ps1
#   powershell -ExecutionPolicy Bypass -File simulate_stm32.ps1 -Count 120 -Broker 192.168.1.218

param(
    [int]$Count = 60,                 # nombre de mesures a envoyer
    [string]$Broker = "localhost"     # adresse du broker Mosquitto
)

$mosquitto = "C:\Program Files\mosquitto\mosquitto_pub.exe"
$inv = [System.Globalization.CultureInfo]::InvariantCulture   # point decimal force

Write-Host "=== Simulateur STM32L475 ===" -ForegroundColor Cyan
Write-Host "Publication sur ${Broker}:1883, $Count mesures (1 par seconde)"
Write-Host "Topics: /temperature, /humidite, /pression"
Write-Host ""

for ($i = 0; $i -lt $Count; $i++) {
    $t = [math]::Round(27.0 + (Get-Random -Minimum -10 -Maximum 10) / 10.0, 2)
    $h = [math]::Round(65.0 + (Get-Random -Minimum -50 -Maximum 50) / 10.0, 2)
    $p = [math]::Round(1020.0 + (Get-Random -Minimum -5 -Maximum 5) / 10.0, 1)
    $ts = $t.ToString($inv); $hs = $h.ToString($inv); $ps = $p.ToString($inv)
    & $mosquitto -h $Broker -t "/temperature" -m $ts
    & $mosquitto -h $Broker -t "/humidite" -m $hs
    & $mosquitto -h $Broker -t "/pression" -m $ps
    Write-Host "[$i] T=$ts H=$hs P=$ps" -ForegroundColor Green
    Start-Sleep -Seconds 1
}

Write-Host ""
Write-Host "=== Simulation terminee ($Count mesures envoyees) ===" -ForegroundColor Cyan
