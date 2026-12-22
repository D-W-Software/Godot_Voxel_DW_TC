#!/usr/bin/env python3
# -*- coding: utf-8 -*-

import re
import sys

if len(sys.argv) < 2:
    print("ERROR: You must run program with file name as argument.")
    sys.exit(50)

fname = sys.argv[1]

# The fuzzer logs random strings, which are not always valid UTF-8.
fileread = open(fname.strip(), "r", encoding="utf-8", errors="replace")
file_contents = fileread.read()

# Every check runs, so that the output names all problems. The exit code is the one of the first problem found, except
# undefined behavior (57), which is only used if there is nothing else: fuzzer.yml skips the reproducer for it.
exit_codes = []

# If find "ERROR: AddressSanitizer:", then happens invalid read or write
# This is critical bug, so we need to fix this as fast as possible
# Example - https://github.com/godotengine/godot/issues/48114#issue-865502805

if file_contents.find("ERROR: AddressSanitizer:") != -1:
    print("FATAL ERROR: An incorrectly used memory was found.")
    exit_codes.append(51)

# There is also possible, that program crashed with or without backtrace.
# Example - https://github.com/godotengine/godot/issues/51620#issue-970308653

if (
    file_contents.find("Program crashed with signal") != -1
    or file_contents.find("Dumping the backtrace") != -1
    or file_contents.find("Segmentation fault (core dumped)") != -1
    or file_contents.find("Aborted (core dumped)") != -1
    or file_contents.find("(core dumped)") != -1
    or file_contents.find("Aborted") != -1

):
    print("FATAL ERROR: Godot has been crashed.")
    exit_codes.append(52)

# Finding memory leaks in Godot is quite difficult, because we need to take into
# account leaks also in external libraries. They are usually provided without
# debugging symbols, so the leak report from it usually has only 2/3 lines,
# so searching for 5 element - "#4 0x" - should correctly detect the vast
# majority of memory leaks
# Example - https://github.com/godotengine/godot/issues/34495#issue-541154242

if file_contents.find("ERROR: LeakSanitizer:") != -1:
    if file_contents.find("#4 0x") != -1:
        print("ERROR: Memory leak was found")
        exit_codes.append(53)

# It may happen that Godot detects leaking nodes/resources and removes them, so
# this possibility should also be handled as a potential error, even if
# LeakSanitizer doesn't report anything
# Example - https://github.com/godotengine/godot/issues/49438#issue-915348285

if file_contents.find("ObjectDB instances leaked at exit") != -1:
    print('ERROR: Memory leak was found (search for "ObjectDB instances leaked at exit" in CI log)')
    exit_codes.append(54)

# UndefinedBehaviorSanitizer reports. Only those located in the voxel module fail the check, except two kinds that every
# run reports and that are no bugs of the module:
# - "not a valid value for type": the fuzzer passes any integer as an enum, and Godot's bindings do not check it.
# - "implicit conversion": well defined in C++, Godot only enables the check to find suspicious code.
# Known errors are listed in misc/suppressions.supp, so they are not in the log.

ubsan_reports = set(re.findall(r"^\S+:\d+:\d+: runtime error: .*$", file_contents, re.MULTILINE))
voxel_reports = sorted(
    report
    for report in ubsan_reports
    if report.startswith("modules/voxel/")
    and "not a valid value for type" not in report
    and "runtime error: implicit conversion" not in report
)
print("UndefinedBehaviorSanitizer: {} reports, {} to fix".format(len(ubsan_reports), len(voxel_reports)))

if voxel_reports:
    print("ERROR: Undefined behavior was found in the voxel module:")
    for report in voxel_reports:
        print("  " + report)
    exit_codes.append(57)

# For now Godot leaks a lot of rendering stuff so for now we just show info
# about it and this needs to be re-enabled after fixing this memory leaks.
# Example - https://github.com/godotengine/godot/issues/47941#issue-859356605

# Blocked by https://github.com/godotengine/godot/issues/46833

if file_contents.find("were leaked") != -1 or file_contents.find("were never freed") != -1:
    print('WARNING: Memory leak was found (search for "were leaked" or "were never freed" in CI log)')
    #sys.exit(60)

# Usually error about trying to free invalid ID is caused by removing wrong object
# Example - https://github.com/godotengine/godot/issues/49623#issue-921610423

# Blocked by Swiftshader bugs in CI

if file_contents.find("Attempted to free invalid ID") != -1:
    print('WARNING: Trying to free invalid object (search for "Attempted to free invalid ID" in CI log)')
    #sys.exit(61)

if file_contents.find("Killed") != -1:
    print('ERROR: CI was killed due one of possible bugs')
    exit_codes.append(62)

if file_contents.find("timeout: sending signal") != -1:
    print('ERROR: timeout of command')
    exit_codes.append(63)

# ASAN_OPTIONS=hard_rss_limit_mb ends the program without an "ERROR: AddressSanitizer:" line
if file_contents.find("hard rss limit exhausted") != -1:
    print("ERROR: Godot used more memory than the limit of AddressSanitizer allows")
    exit_codes.append(64)

# Printed by Qarminer when its time is over. Without it, Godot did not start or ended early for an unknown reason.
if file_contents.find("Ending test") == -1:
    print("ERROR: The fuzzer did not run to its end")
    exit_codes.append(65)

if not exit_codes:
    print("No problem was found.")
    sys.exit(0)

sys.exit(next((code for code in exit_codes if code != 57), 57))
