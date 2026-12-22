#!/bin/bash
# TEMPORARY. For each class of shard $1/$2: fuzz it alone; on a crash, exclude the last called function and retry.
S=$1; N=$2; B=$PWD/bin/godot.linuxbsd.editor.dev.x86_64.llvm.san
export UBSAN_OPTIONS=suppressions=$PWD/modules/voxel/misc/suppressions.supp
awk '/^custom_classes:/{f=1;next} f&&NF==0{exit} f' modules/voxel/misc/fuzzer_config.txt | awk "NR%$N==$S" > classes
one() {
  c=$1; d=fz-$c; cp -r fuzzer $d; ex=""
  for t in 1 2 3 4 5 6 7 8; do
    { echo "use_parent_methods: true"; echo "add_to_tree: true"; echo "custom_classes:"; echo $c; echo
      sed -n '/^disabled_classes_append/,$p' modules/voxel/misc/fuzzer_config.txt; for e in $ex; do echo $e; done; } > $d/settings.txt
    timeout -k 5 100 xvfb-run -a $B FunctionExecutor.tscn 45 $3 --path $d --headless > $d.log 2>&1; r=$?
    if grep -q "There is no classes" $d.log; then echo "SKIP $c"; break; fi
    if grep -q "ERROR: AddressSan\|Program crashed\|ERROR: .*Sanitizer: \(SEGV\|allocation\|heap\|stack\)" $d.log; then k=crash; elif [ $r = 124 -o $r = 137 ]; then k=timeout; else echo "OK $c frames=$(grep -c '^####.* '$c' ' $d.log) rc=$r scripterr=$(grep -c 'SCRIPT ERROR' $d.log) excluded:$ex"; break; fi
    l=$(grep -- '--- executing with' $d.log | tail -1); f=$(echo "$l" | sed 's/^[^.]*\.\([A-Za-z_0-9]*\) .*/\1/')
    { echo "BAD $k $c.$f :: $(grep 'temp_variable' $d.log | tail -1 | cut -c1-160)"
      grep "ERROR: AddressSan\|AddressSanitizer: \|crashed with\|FATAL\|_err_flush\|SUMMARY: Addr" $d.log | tail -2 | cut -c1-220
      grep "^    #[0-9]\|^\[[0-9]*\]" $d.log | sed -n '/ERROR/,$p;1,60p' | tail -60 | grep -m3 "voxel" | sed 's/(main[^)]*)//;s# at /home.*/Godot_Voxel_DW_TC/# #' | cut -c1-230; } | sed "s/^/  /"
    ex="$ex $f"
  done
  rm -rf $d
}
xargs -P 3 -I{} bash -c "$(declare -f one); B=$B; one {}" < classes
