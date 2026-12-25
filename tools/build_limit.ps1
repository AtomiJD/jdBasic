# Runs a build script at below-normal priority on the lower half of the
# logical cores, so the machine stays usable while it compiles. The limits
# are set on this process; cmd, cl.exe and link.exe inherit them. Where the
# core mask cannot be set (more than one processor group, 126 cores or
# more), the build runs on all cores at below-normal priority.
# Usage: build_limit.ps1 <script.bat> [arguments of the script]
param([string]$Script, [Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest)
$half = [Math]::Max(1, [Math]::Floor([Environment]::ProcessorCount / 2))
$self = [System.Diagnostics.Process]::GetCurrentProcess()
if ($half -lt 63) {
    try { $self.ProcessorAffinity = [IntPtr](([long]1 -shl $half) - 1) } catch {}
}
$self.PriorityClass = 'BelowNormal'
& cmd.exe /c $Script @Rest
exit $LASTEXITCODE
