param(
	[Parameter(Mandatory = $true)][string]$ObjDir,
	[Parameter(Mandatory = $true)][string]$Output,
	[string]$DumpbinDir = "",
	[string]$ItemsLog = ""
)

# Generates a linker .def exporting every engine symbol in namespace Rune from
# Core's object files. Used by the Windows Core SharedLib pre-link step so
# project modules and the Client can link against the engine import library.
$ErrorActionPreference = "Stop"

function Resolve-Dumpbin {
	param([string]$HintDir)
	$candidates = New-Object System.Collections.Generic.List[string]
	if ($HintDir) {
		$parts = $HintDir.Trim().Trim('"') -split ";"
		foreach ($part in $parts) {
			$clean = $part.Trim().Trim('"')
			if ($clean) {
				if (Test-Path -LiteralPath $clean -PathType Leaf) {
					$candidates.Add($clean)
				}
				$candidates.Add((Join-Path $clean "dumpbin.exe"))
				$candidates.Add((Join-Path $clean "bin\Hostx64\x64\dumpbin.exe"))
			}
		}
	}
	if ($env:VCToolsInstallDir) {
		$candidates.Add((Join-Path $env:VCToolsInstallDir "bin\Hostx64\x64\dumpbin.exe"))
	}
	$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
	if (Test-Path -LiteralPath $vswhere) {
		$install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
		if ($install) {
			$vcTools = Join-Path $install.Trim() "VC\Tools\MSVC"
			if (Test-Path -LiteralPath $vcTools) {
				Get-ChildItem -LiteralPath $vcTools -Directory | Sort-Object Name -Descending | ForEach-Object {
					$candidates.Add((Join-Path $_.FullName "bin\Hostx64\x64\dumpbin.exe"))
				}
			}
		}
	}
	foreach ($candidate in $candidates) {
		if (Test-Path -LiteralPath $candidate) {
			return $candidate
		}
	}
	throw "dumpbin.exe not found. Pass -DumpbinDir or run from a Visual Studio developer environment."
}

$dumpbin = Resolve-Dumpbin -HintDir $DumpbinDir
$objects = @()
if ($ItemsLog -and (Test-Path -LiteralPath $ItemsLog)) {
	# Restrict to the current project's object list so deleted or renamed sources
	# left behind in the intermediate directory are never exported.
	$objects = @(Get-Content -LiteralPath $ItemsLog |
		ForEach-Object { ($_ -split ";")[-1].Trim() } |
		Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } |
		Select-Object -Unique)
}
if ($objects.Count -eq 0) {
	$objects = @(Get-ChildItem -LiteralPath $ObjDir -Filter *.obj -Recurse -ErrorAction SilentlyContinue |
		Select-Object -ExpandProperty FullName)
}
if ($objects.Count -eq 0) {
	throw "No object files found in '$ObjDir'."
}

$symbols = New-Object System.Collections.Generic.HashSet[string]
$batchSize = 100
for ($start = 0; $start -lt $objects.Count; $start += $batchSize) {
	$end = [Math]::Min($start + $batchSize - 1, $objects.Count - 1)
	$batch = $objects[$start..$end]
	$matches = & $dumpbin /nologo /symbols /RAWDATA:NONE @batch 2>$null |
		Select-String -Pattern '@Rune@@|@ImGui@@|@ImDrawList@@|@ImGuizmo@@|@TextEditor@@|@JPH@@|@fastgltf@@|@simdjson@@|(TextEditor|ImDrawList|ImGuizmo)@@|\| (glfw|_glfw|vma|stbi_|lua|ImGui_Impl|\?(glfw|_glfw|vma|stbi_|lua|ImGui_Impl|ImHashStr|ImDrawList))'
	foreach ($match in $matches) {
		$line = $match.Line
		if ($line -notmatch "\sExternal\s") {
			continue
		}
		if ($line -notmatch "SECT[0-9A-Fa-f]+") {
			continue
		}
		$bar = $line.IndexOf("|")
		if ($bar -lt 0) {
			continue
		}
		$symbol = $line.Substring($bar + 1).Trim()
		$space = $symbol.IndexOf(" ")
		if ($space -ge 0) {
			$symbol = $symbol.Substring(0, $space)
		}
		if ($symbol.StartsWith("??_C@") -or $symbol.StartsWith("??_G") -or $symbol.StartsWith("??_E") -or
			$symbol.StartsWith('$pdata$') -or $symbol.StartsWith('$unwind$')) {
			# String literals, scalar/vector deleting destructors and unwind tables
			# are not valid public exports.
			continue
		}
		$export = $false
		$runeIndex = $symbol.IndexOf("@Rune@@")
		if ($runeIndex -ge 0) {
			# Skip std:: template instantiations parameterized on Rune types; they
			# are inline in consumer translation units and not part of the ABI.
			$templateIndex = $symbol.IndexOf("?$")
			if ($templateIndex -lt 0 -or $templateIndex -gt $runeIndex) {
				$export = $true
			}
		}
		if (-not $export) {
			$vendorTokens = @('@ImGui@@', '@ImDrawList@@', '@ImGuizmo@@', '@TextEditor@@', '@JPH@@', '@fastgltf@@', '@simdjson@@')
			$ownerIndex = -1
			foreach ($token in $vendorTokens) {
				$index = $symbol.IndexOf($token)
				if ($index -ge 0 -and ($ownerIndex -lt 0 -or $index -lt $ownerIndex)) {
					$ownerIndex = $index
				}
			}
			if ($ownerIndex -ge 0) {
				$templateIndex = $symbol.IndexOf("?$")
				if ($templateIndex -lt 0 -or $templateIndex -gt $ownerIndex) {
					$export = $true
				}
			}
		}
		if (-not $export -and $symbol -match '^\?\?[0-9A-Za-z_]*?(TextEditor|ImDrawList|ImGuizmo|ImGui)@@') {
			# Constructors, destructors and RTTI/vftable symbols for global-scope
			# vendor classes (e.g. ??0TextEditor@@, ??_7ImDrawList@@).
			$export = $true
		}
		if (-not $export -and $symbol -match "^(glfw|_glfw|vma|stbi_|lua|ImGui_Impl)") {
			$export = $true
		}
		if (-not $export -and $symbol -match "^\?(glfw|_glfw|vma|stbi_|lua|ImGui_Impl|ImHashStr|ImDrawList)") {
			$export = $true
		}
		if (-not $export) {
			continue
		}
		[void]$symbols.Add($symbol)
	}
}

if ($symbols.Count -eq 0) {
	throw "No Rune engine symbols found in '$ObjDir'."
}

$sorted = @($symbols)
[Array]::Sort($sorted, [System.StringComparer]::Ordinal)
$outputDir = Split-Path -Parent $Output
if ($outputDir -and -not (Test-Path -LiteralPath $outputDir)) {
	New-Item -ItemType Directory -Path $outputDir | Out-Null
}
$writer = New-Object System.IO.StreamWriter($Output, $false, [System.Text.Encoding]::ASCII)
try {
	$writer.WriteLine("EXPORTS")
	foreach ($symbol in $sorted) {
		$writer.WriteLine("    $symbol")
	}
}
finally {
	$writer.Close()
}
Write-Host "Generated $($sorted.Count) Core exports in $Output"
