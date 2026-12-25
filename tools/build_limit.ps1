# Runs a build script at below-normal priority on the lower half of the
# logical cores, so the machine stays usable while it compiles. The limits
# are set on this process; cmd, cl.exe and link.exe inherit them.
# Usage: build_limit.ps1 <script.bat> [arguments of the script]
param([string]$Script, [Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest)
$half = [Math]::Max(1, [Math]::Floor([Environment]::ProcessorCount / 2))
$self = [System.Diagnostics.Process]::GetCurrentProcess()
if ($half -lt 64) { $self.ProcessorAffinity = [IntPtr](([long]1 -shl $half) - 1) }
$self.PriorityClass = 'BelowNormal'
& cmd.exe /c $Script @Rest
exit $LASTEXITCODE
