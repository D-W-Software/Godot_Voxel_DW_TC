extends Node

# Fork: tests can be filtered from the command line, after `--`:
# `--include=test_a,test_b` and `--exclude=test_c` (the "includes"/"excludes" options of VoxelEngine.run_tests()).
func _ready() -> void:
	if VoxelEngine.has_method("run_tests"):
		var options := {}
		for arg in OS.get_cmdline_user_args():
			for key in ["include", "exclude"]:
				var prefix: String = "--" + key + "="
				if arg.begins_with(prefix):
					options[key + "s"] = Array(arg.substr(prefix.length()).split(",", false))
		VoxelEngine.call_deferred("run_tests", options)
	else:
		push_error("Tests not available")
