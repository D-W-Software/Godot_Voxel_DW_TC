#!/usr/bin/env bash
# Shared code graph (graphify) of origin/dev, for token-efficient navigation by agents and humans.
# The graph lives in a detached, read-only worktree of origin/dev beside the main checkout: <main checkout>.graph
# (override with VOXEL_GRAPH_DIR). Never edit files there.
#
#   bash misc/graph.sh status                  graph commit vs origin/dev
#   bash misc/graph.sh refresh                 move the snapshot to the latest origin/dev and update the graph
#   bash misc/graph.sh query "<question>" [--budget N]
#   bash misc/graph.sh explain "<symbol or node id>"
#   bash misc/graph.sh path "<A>" "<B>" --undirected
#   bash misc/graph.sh report                  path of GRAPH_REPORT.md
set -euo pipefail

here=$(git rev-parse --show-toplevel)
main=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")
snap="${VOXEL_GRAPH_DIR:-$main.graph}"
graph="$snap/graphify-out/graph.json"
cmd="${1:-help}"
[ $# -gt 0 ] && shift

need_graph() {
	if [ ! -f "$graph" ]; then
		echo "No graph yet at $graph: run 'bash misc/graph.sh refresh' first." >&2
		exit 1
	fi
}

case "$cmd" in
refresh)
	command -v graphify >/dev/null || { echo "graphify is not installed (uv tool install graphifyy)." >&2; exit 1; }
	git -C "$main" fetch -q origin dev
	if [ ! -e "$snap/.git" ]; then
		git -C "$main" worktree add -q --detach "$snap" origin/dev
	else
		git -C "$snap" checkout -q -f --detach origin/dev
	fi
	# Until .graphifyignore is on dev, use this checkout's copy so thirdparty/ and docs stay out of the graph.
	[ -f "$snap/.graphifyignore" ] || cp "$here/.graphifyignore" "$snap/"
	# Keep the output short: drop the extractor's per-run parser warnings and tips; show everything on failure.
	if ! out=$(cd "$snap" && graphify update . --force 2>&1); then
		echo "$out" | tail -n 20 >&2
		exit 1
	fi
	echo "$out" | grep -Ev '^ *(warning:|Tip:)|not classified' | tail -n 3 || true
	echo "graph is at origin/dev $(git -C "$snap" rev-parse --short HEAD)"
	;;
status)
	if [ ! -e "$snap/.git" ]; then
		echo "no graph snapshot at $snap: run 'bash misc/graph.sh refresh'"
		exit 0
	fi
	git -C "$main" fetch -q origin dev || true
	at=$(git -C "$snap" rev-parse --short HEAD)
	dev=$(git -C "$main" rev-parse --short origin/dev)
	if [ "$at" = "$dev" ]; then
		echo "graph current: origin/dev $dev"
	else
		echo "graph STALE: built at $at, origin/dev is $dev; run 'bash misc/graph.sh refresh'"
	fi
	;;
query | explain | path)
	need_graph
	graphify "$cmd" "$@" --graph "$graph"
	;;
report)
	need_graph
	echo "$snap/graphify-out/GRAPH_REPORT.md"
	;;
*)
	sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
	;;
esac
