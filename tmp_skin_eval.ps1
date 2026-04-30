$p='Library/e22cce0c961ad07a-3a2935f0d7d89824.gena'
$b=[IO.File]::ReadAllBytes((Resolve-Path $p))
function U32([int]$o){[BitConverter]::ToUInt32($b,$o)}
function I32([int]$o){[BitConverter]::ToInt32($b,$o)}
function F32([int]$o){[BitConverter]::ToSingle($b,$o)}
function MatMul($A,$B){
  $C=New-Object 'double[]' 16
  for($r=0;$r -lt 4;$r++){
    for($c=0;$c -lt 4;$c++){
      $sum=0.0
      for($k=0;$k -lt 4;$k++){$sum += $A[$r*4+$k]*$B[$k*4+$c]}
      $C[$r*4+$c]=$sum
    }
  }
  return ,$C
}
function MatTrans([double]$x,[double]$y,[double]$z){ @(1.0,0.0,0.0,$x, 0.0,1.0,0.0,$y, 0.0,0.0,1.0,$z, 0.0,0.0,0.0,1.0) }
function MatScale([double]$x,[double]$y,[double]$z){ @($x,0.0,0.0,0.0, 0.0,$y,0.0,0.0, 0.0,0.0,$z,0.0, 0.0,0.0,0.0,1.0) }
function MatRotQ([double]$x,[double]$y,[double]$z,[double]$w){
  $xx=$x*$x; $yy=$y*$y; $zz=$z*$z
  $xy=$x*$y; $xz=$x*$z; $yz=$y*$z
  $xw=$x*$w; $yw=$y*$w; $zw=$z*$w
  @(1.0-2.0*($yy+$zz),2.0*($xy-$zw),2.0*($xz+$yw),0.0,
    2.0*($xy+$zw),1.0-2.0*($xx+$zz),2.0*($yz-$xw),0.0,
    2.0*($xz-$yw),2.0*($yz+$xw),1.0-2.0*($xx+$yy),0.0,
    0.0,0.0,0.0,1.0)
}
function MatTRS([double]$tx,[double]$ty,[double]$tz,[double]$qx,[double]$qy,[double]$qz,[double]$qw,[double]$sx,[double]$sy,[double]$sz){
  $T=MatTrans $tx $ty $tz
  $R=MatRotQ $qx $qy $qz $qw
  $S=MatScale $sx $sy $sz
  return MatMul (MatMul $T $R) $S
}
$tm=U32 20
$payload=24+$tm
$sc=U32 72
$so=U32 76
$boneBase=$payload+$so
$parents=New-Object 'int[]' $sc
$locals=New-Object object[] $sc
$invBinds=New-Object object[] $sc
for($i=0;$i -lt $sc;$i++){
  $bo=$boneBase+($i*120)
  $parents[$i]=I32 $bo
  $ib=New-Object 'double[]' 16
  for($j=0;$j -lt 16;$j++){$ib[$j]=[double](F32 ($bo+8+($j*4)))}
  $invBinds[$i]=,$ib
  $tx=[double](F32 ($bo+72));$ty=[double](F32 ($bo+76));$tz=[double](F32 ($bo+80))
  $qx=[double](F32 ($bo+88));$qy=[double](F32 ($bo+92));$qz=[double](F32 ($bo+96));$qw=[double](F32 ($bo+100))
  $len=[math]::Sqrt($qx*$qx+$qy*$qy+$qz*$qz+$qw*$qw)
  if($len -gt 1.0e-8){$qx/=$len;$qy/=$len;$qz/=$len;$qw/=$len}else{$qx=0;$qy=0;$qz=0;$qw=1}
  $sx=[double](F32 ($bo+104));$sy=[double](F32 ($bo+108));$sz=[double](F32 ($bo+112))
  $locals[$i]=MatTRS $tx $ty $tz $qx $qy $qz $qw $sx $sy $sz
}
$globals=New-Object object[] $sc
for($i=0;$i -lt $sc;$i++){
  $p=$parents[$i]
  if($p -ge 0 -and $p -lt $sc){$globals[$i]=MatMul $globals[$p] $locals[$i]} else {$globals[$i]=$locals[$i]}
}
$f0=MatMul $globals[0] $invBinds[0]
$maxDevFromBone0=0.0
$maxDevFromIdentity=0.0
for($i=0;$i -lt $sc;$i++){
  $f=MatMul $globals[$i] $invBinds[$i]
  $d0=0.0
  $di=0.0
  for($j=0;$j -lt 16;$j++){
    $dv=$f[$j]-$f0[$j]
    $d0 += $dv*$dv
    $id=0.0; if($j -eq 0 -or $j -eq 5 -or $j -eq 10 -or $j -eq 15){$id=1.0}
    $dv2=$f[$j]-$id
    $di += $dv2*$dv2
  }
  $d0=[math]::Sqrt($d0)
  $di=[math]::Sqrt($di)
  if($d0 -gt $maxDevFromBone0){$maxDevFromBone0=$d0}
  if($di -gt $maxDevFromIdentity){$maxDevFromIdentity=$di}
}
"bones=$sc maxFinalDeviationFromBone0=$maxDevFromBone0 maxFinalDeviationFromIdentity=$maxDevFromIdentity"
