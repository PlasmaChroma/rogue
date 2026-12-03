<#
.SYNOPSIS
    Convert Kenney's "RPG Audio" and "Impact Sounds" packs (CC0) into the
    WAV files the Rogue sound system loads, named by game event.

.DESCRIPTION
    Download both packs from kenney.nl (Download -> "Continue without
    donating"), then:

        .\sound\tools\import_kenney.ps1 -RpgZip  ~\Downloads\kenney_rpg-audio.zip `
                                        -ImpactZip ~\Downloads\kenney_impact-sounds.zip

    Output goes to sound\assets\kenney\.  Events Kenney has no sound for
    (magic, potions, jingles, most ambience) are left out on purpose;
    load this folder ahead of the placeholders so those fill the gaps:
        snd_init("sound/assets/kenney;sound/assets/placeholder")

    The mapping is the $map table below: event stem -> source files.
    Each source becomes one variant (<event>.wav, <event>_1.wav, ...).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$RpgZip,
    [Parameter(Mandatory)] [string]$ImpactZip,
    [string]$OutDir = (Join-Path $PSScriptRoot '..\assets\kenney'),
    [string]$Ffmpeg = 'ffmpeg'
)

$ErrorActionPreference = 'Stop'

# r: = RPG Audio pack, i: = Impact Sounds pack (files under Audio\, no .ogg)
$map = [ordered]@{
    player_hit   = 'r:knifeSlice', 'r:knifeSlice2', 'i:impactPunch_medium_000',
                   'i:impactPunch_medium_001', 'i:impactPunch_medium_002'
    player_crit  = 'r:chop', 'i:impactPunch_heavy_003', 'i:impactPunch_heavy_004'
    player_miss  = 'r:cloth1', 'r:cloth2'
    monster_hit  = 'i:impactPunch_heavy_000', 'i:impactPunch_heavy_001',
                   'i:impactPunch_heavy_002', 'i:impactPunch_medium_003',
                   'i:impactPunch_medium_004'
    monster_miss = 'r:cloth3', 'r:cloth4'
    monster_die  = 'i:impactSoft_heavy_000', 'i:impactSoft_heavy_001',
                   'i:impactSoft_heavy_002', 'i:impactSoft_heavy_003',
                   'i:impactSoft_heavy_004'
    throw        = 'r:drawKnife1', 'r:drawKnife2'
    # ("shoot" is layered from wood + cloth below: neither pack has a bow)
    missile_hit  = 'i:impactSoft_medium_000', 'i:impactSoft_medium_001',
                   'i:impactSoft_medium_002', 'i:impactSoft_medium_003',
                   'i:impactSoft_medium_004'
    missile_miss = 'i:impactWood_light_000', 'i:impactWood_light_001',
                   'i:impactWood_light_002', 'i:impactWood_light_003',
                   'i:impactWood_light_004'
    pickup       = 'r:handleSmallLeather', 'r:handleSmallLeather2',
                   'r:beltHandle1', 'r:beltHandle2'
    gold         = 'r:handleCoins', 'r:handleCoins2'
    drop         = 'r:dropLeather', 'i:impactGeneric_light_000',
                   'i:impactGeneric_light_001', 'i:impactGeneric_light_002'
    equip        = 'r:clothBelt', 'r:drawKnife3', 'r:metalClick'
    unequip      = 'r:clothBelt2', 'r:metalLatch'
    read         = 'r:bookFlip1', 'r:bookFlip2', 'r:bookFlip3'
    door         = 'r:doorOpen_1', 'r:doorOpen_2'
    trap         = 'i:impactMetal_heavy_000', 'i:impactMetal_heavy_001',
                   'i:impactMetal_heavy_002'
    amb_creak    = 'r:creak1', 'r:creak2', 'r:creak3'
    amb_stone    = 'i:impactMining_000', 'i:impactMining_001', 'i:impactMining_002',
                   'i:impactMining_003', 'i:impactMining_004'
}

# Stairs: three footsteps stitched into one "going down" sound per variant.
$stairs = @(
    @('i:footstep_concrete_000', 'i:footstep_concrete_001', 'i:footstep_concrete_002'),
    @('i:footstep_concrete_003', 'i:footstep_concrete_004', 'i:footstep_concrete_000')
)

# Bow shot: a wooden knock for the bow limbs (pitched down, muffled) under a
# sped-up cloth swish for the arrow leaving.  [wood, swish, wood pitch].
$shoot = @(
    @('i:impactWood_light_000',  'r:cloth2', 0.90),
    @('i:impactWood_light_002',  'r:cloth4', 0.85),
    @('i:impactPlank_medium_001', 'r:cloth1', 0.95)
)

if (!(Get-Command $Ffmpeg -ErrorAction SilentlyContinue)) {
    throw "ffmpeg not found; pass -Ffmpeg <path to ffmpeg.exe>"
}

# Unpack into a fresh temp folder (never into the repo).
$work = Join-Path ([IO.Path]::GetTempPath()) ("rogue_kenney_" + [guid]::NewGuid().ToString('N'))
$src = @{ r = Join-Path $work 'rpg'; i = Join-Path $work 'impact' }
Expand-Archive -LiteralPath $RpgZip -DestinationPath $src.r
Expand-Archive -LiteralPath $ImpactZip -DestinationPath $src.i

function Resolve-Source([string]$ref) {
    $pack, $name = $ref -split ':', 2
    $path = Join-Path (Join-Path $src[$pack] 'Audio') "$name.ogg"
    if (!(Test-Path -LiteralPath $path)) { throw "missing in pack: $ref" }
    $path
}

function Get-VariantName([string]$stem, [int]$index) {
    if ($index -eq 0) { "$stem.wav" } else { "${stem}_$index.wav" }
}

try {
    New-Item -ItemType Directory -Force $OutDir | Out-Null
    Get-ChildItem -LiteralPath $OutDir -Filter *.wav | Remove-Item
    $count = 0

    foreach ($stem in $map.Keys) {
        $i = 0
        foreach ($ref in $map[$stem]) {
            $out = Join-Path $OutDir (Get-VariantName $stem $i)
            & $Ffmpeg -hide_banner -loglevel error -y -i (Resolve-Source $ref) `
                -c:a pcm_s16le $out
            if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed on $ref" }
            $i++; $count++
        }
    }

    $i = 0
    foreach ($steps in $stairs) {
        $inputs = foreach ($ref in $steps) { '-i'; Resolve-Source $ref }
        $out = Join-Path $OutDir (Get-VariantName 'stairs' $i)
        & $Ffmpeg -hide_banner -loglevel error -y @inputs -filter_complex `
            '[1]adelay=300|300[b];[2]adelay=600|600,volume=0.8[c];[0][b][c]amix=inputs=3:normalize=0' `
            -c:a pcm_s16le $out
        if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed building stairs" }
        $i++; $count++
    }

    $i = 0
    foreach ($layers in $shoot) {
        $wood, $swish, $pitch = $layers
        $out = Join-Path $OutDir (Get-VariantName 'shoot' $i)
        $graph = ("[0]aformat=channel_layouts=stereo,aresample=44100,asetrate={0},aresample=44100," +
                  "lowpass=f=1800,volume=0.8[w];" +
                  "[1]aformat=channel_layouts=stereo,aresample=44100,asetrate=70560,aresample=44100," +
                  "highpass=f=1400,atrim=0:0.22,afade=t=out:st=0.06:d=0.16,adelay=12|12,volume=1.1[s];" +
                  "[w][s]amix=inputs=2:normalize=0,atrim=0:0.6") -f [int](44100 * $pitch)
        & $Ffmpeg -hide_banner -loglevel error -y -i (Resolve-Source $wood) -i (Resolve-Source $swish) `
            -filter_complex $graph -c:a pcm_s16le $out
        if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed building shoot" }
        $i++; $count++
    }

    Copy-Item -LiteralPath (Join-Path $src.r 'License.txt') (Join-Path $OutDir 'LICENSE-kenney-rpg-audio.txt')
    Copy-Item -LiteralPath (Join-Path $src.i 'License.txt') (Join-Path $OutDir 'LICENSE-kenney-impact-sounds.txt')
    Write-Host "Wrote $count sounds to $((Resolve-Path $OutDir).Path)"
}
finally {
    Remove-Item -Recurse -Force -LiteralPath $work -ErrorAction SilentlyContinue
}
