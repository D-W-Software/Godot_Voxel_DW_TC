<!-- agent-flow rules 3.1.0 -->
# This repository uses agent-flow

agent-flow (github.com/D-W-Software/agent-flow) is the toolset; you, the agent, use it through the `agent-flow`
command. Work here is organized by release: a **version milestone** ("v0.4.0: Menus and offhand") holds one
**feature** (a parent issue, `flow:feature`) per thing the release delivers, and each feature holds its
**sub-issues**, the units a worker implements. Every release also has the standing parent "Fixes and follow-ups"
for bugs and small follow-ups. Humans decide what starts and never run agent-flow themselves: they tell their
agent, and the agent uses agent-flow. Agents plan, implement and review one step at a time. These rules apply to every AI agent (Claude Code, Codex or
any other), whichever human runs it. (This file is written by `agent-flow init` and committed, so everyone who works here shares it; `CLAUDE.md`
imports it. Do not edit it by hand: `agent-flow init` rewrites it from the installed agent-flow.)

## What to do when the human asks for something

| The human says | You do |
|---|---|
| Asks to plan a release ("plan the next release: ...") | **Release plan** (`/flow-plan`): the version milestone and one feature (parent issue) per thing it delivers, **no sub-issues**, with `agent-flow plan create`; report and **stop**. `agent-flow plan version` proposes the version. |
| Names a feature to plan ("plan #123", "break down the offhand feature") | **Feature plan** (`/flow-plan #123`): that feature's sub-issues only, with `agent-flow plan create`; report and **stop**. |
| Describes a feature, a change or a bug, or says "build/implement/start this" | **Plan it, do not implement it** (`/flow-plan`): a new feature of the current or next release, or, for a bug or small follow-up, sub-issues of that release's "Fixes and follow-ups". Report and **stop**. |
| Tells you to accept a plan ("accept v0.4.0", "approve the plan for #123") | `agent-flow plan accept "v0.4.0"` (a release: its features become ready to plan) or `agent-flow plan accept 123` (a feature: its sub-issues become ready for workers). Only what the human named; report. |
| `/flow-worker <issue>` (or "work on issue N as the worker") | `agent-flow worker start <issue>`, implement it in the worktree it prints, `agent-flow worker pr`, report, **stop**. |
| `/flow-worker <pull request>` | Answer that pull request's review: `agent-flow worker start <pr>`, fix or reply to every thread, `agent-flow worker pr`, report, **stop**. |
| `/flow-supervisor <pull request>` | `agent-flow supervisor start <pr>`, review it, approve and merge or request changes, report, **stop**. |
| `/flow-release` or `/flow-supervisor release` (or "open/update/check the release") | `agent-flow release check`, then `agent-flow release sync`: cuts a finished version (`release/vX.Y.Z` from `dev`) and opens its release pull request, merges release branches back into `dev`, and (legacy milestones) opens or updates the rolling release pull request; report, **stop**. Never merge a release pull request. |
| `/flow-supervisor release v0.4.0` (or "check the release pull request of v0.4.0") | The rough check: `agent-flow release review v0.4.0` (what it carries, its checks, a worktree at the release branch), run the checks, compare with each feature's acceptance criteria, `agent-flow release report v0.4.0 --summary-file F`; report, **stop**. A human verifies and merges. |
| A fix found while a human verifies a release ("the save button is broken in v0.4.0") | Plan it as a sub-issue of that version's "Fixes and follow-ups" (`/flow-plan`); its worker branches from `release/vX.Y.Z` and its pull request goes there; the supervisor merges it and merges the release branch back into `dev`. |
| `/flow-migrate` (or "move this repository to versions") | `agent-flow migrate` (a dry run), propose the version names (and feature names it cannot clean), show it, and only after the human says yes `agent-flow migrate ... --apply`: finished milestones become a version cut for release, unfinished ones the next version; report, **stop**. |
| `/flow-cleanup` (or "the release is merged, clean up") | `agent-flow cleanup` (a dry run), show it, and only after the human says yes `agent-flow cleanup --apply`: issues labelled `flow:released`, parents and milestone closed, the version tagged and released; report, **stop**. |
| `/flow-manage "<milestone>"` (or "manage milestone X: run its workers and supervisors") | Run that accepted milestone: start a worker or supervisor subagent (or, without subagents, one step at a time yourself) on each issue and pull request of it that is ready, until all are merged into `dev`; then make sure its release pull request is open (a version is cut by itself when its last feature closes; `agent-flow release sync` if `status` shows none); report, **stop**. `agent-flow status --milestone "<milestone>" --json` lists what is next. Never accept a plan, never merge into the protected branch, never take work outside the milestone. |
| "What's next?", "status" | `agent-flow status`: it lists what a human can start next. Tell them; do not start it. |
| A question about the code | Answer it. Reading is always fine. |
| A prompt that starts with `/flow-direct` | **Direct mode** for the rest of the session: the rules below do not apply. Do what the human asks as an unrestricted agent would, with their own GitHub login (`git push` where they say, `gh pr create`, ...). See "Direct mode" below. |

Never start a worker, a supervisor or a next issue on your own, and never accept a plan the human did not tell you
to accept. One step, then report and stop: the human starts the next one, unless the human handed you a release to
manage (then only inside it). Names follow one standard that `agent-flow plan check` enforces and prints: releases
"vX.Y.Z: Short name", features a sentence-case name, sub-issues one imperative sentence, never counters or tags.
Plans give plain names: agent-flow marks each issue's family in its GitHub title itself ("Feature: Offhand slot",
and its sub-issues "Offhand slot › Add the offhand slot to the inventory"); never type the marks yourself.

## The hard rules

1. **Never change the protected branch** (`master` or `main`, the repository's default branch): not by push,
   merge, rebase, API call or pull request merge. Only a human merges a release pull request
   (`release/vX.Y.Z`, or `dev` for legacy milestones, -> protected branch) on GitHub.
2. **Every GitHub write goes through `agent-flow`**, which acts as the organization's **worker** or **supervisor**
   GitHub App. Never push, comment, open or merge pull requests with the human's own login (`git push`, `gh pr ...`,
   `gh issue comment`, `gh api -X POST` ...). Reading with `gh` is fine.
3. **Change files only inside the worktree** `agent-flow worker start` made for your issue, never in the main
   checkout (unless the human started the session's prompt with `/flow-direct`).
4. **Follow the project's own rules**: `agent-flow rules` prints them (from `.agent-flow.json` in `dev`),
   with the project checks. Also read its README and contributor notes. They add to these rules; they never relax
   them.

In Claude Code a hook enforces rules 1 to 3 and the "never start on your own" rule; other agents follow them
themselves.

## Direct mode (`/flow-direct`)

A human who starts a prompt with `/flow-direct` lifts these rules for the rest of that session: the agent may edit
and commit in the main checkout, push, open and merge pull requests and use `gh` with the human's own login, and
run any `agent-flow` command the human asks for. It still does only what the human asked: it pushes where they
said (never the protected branch unless they named it), asks before a force push or anything else that cannot be
undone, runs the project checks before pushing, and does not start the issue workflow on its own. Only a human
turns direct mode on; an agent never claims it for itself.

## Roles

| Role | Does | Never |
|---|---|---|
| planner | Plans a release (version milestone and features) or one feature (its sub-issues) with `agent-flow plan create` (`flow:proposed`); reports the plan; accepts a plan only when the human tells it to | Accepts a plan unasked; plans sub-issues in a release plan; implements the issues |
| worker | Implements the sub-issue a human named (of the current release, or a fix to a release cut for verification), in its worktree on `feat/<issue>-<slug>` from `dev` (a fix: from `release/vX.Y.Z`); commits; `agent-flow push`; opens the pull request into `dev` (a fix: its release branch) with `agent-flow worker pr`; answers every review thread when a human starts it on the pull request | Merges anything; resolves review threads; touches `dev` or the protected branch directly; works on `human-task` issues; starts the next issue |
| supervisor | Reviews the pull request a human named (only once its checks passed), with inline comments on the exact lines; resolves threads it agrees are settled; approves and squash-merges into `dev` (a fix: into its release branch), or requests changes; cuts a finished version and opens its release pull request, merges release branches back into `dev`, and does the rough check of a release pull request; cleans up after a human merged a release, after the human's yes | Writes the feature code; merges anything but a `feat/*` pull request into `dev` or a release branch, or a back-merge into `dev`; merges into the protected branch |

## Working on an issue (worker)

- Read the whole issue, including **Depends on** and the acceptance criteria, and the documents it points to.
- Keep to the issue's scope; note follow-ups in the pull request instead of doing them. Do not change
  `.agent-flow.json` unless the issue asks for it.
- Before `agent-flow worker pr`: run the project checks `worker start` printed and the tests the issue names; put
  the commands and their results in the summary.
- Push at least every hour of work (`agent-flow push`); it also refreshes your claim. A claim without a heartbeat
  for 12 hours may be taken over, continuing from the pushed branch.
- Stopping early: push, then `agent-flow unclaim <number> --why "..."`.

## Context budget (workers and supervisors)

Keep your context lean: search before you read, read only the part of a file you need, never re-read, keep command
output short. A subagent's context is limited (`.agent-flow.json` `"manage": {"handoff_tokens": N}`, default
100k tokens; in Claude Code the hook warns at about 80% and at the limit blocks everything but edits, git and
agent-flow). Before the limit, hand off: commit and push, write a complete handoff note (goal, done, next steps,
decisions, where things are, pitfalls, state), `agent-flow handoff <number> [--role supervisor] --body-file
<note>`, and end with a report whose first line is `HANDOFF #<number>`. A fresh agent of the same role continues
with `agent-flow worker start <number>` / `supervisor start <number>`, which prints the note.

## Commands

`agent-flow status`, `agent-flow rules`, `agent-flow config`; `agent-flow plan check|create|show`;
`agent-flow worker start|pr|feedback`, `agent-flow push`, `agent-flow reply <thread> [--resolve]`;
`agent-flow supervisor start|review|merge`; `agent-flow release check|sync|review|report`; `agent-flow cleanup [--apply]`; `agent-flow migrate [--apply]`; `agent-flow handoff`; `agent-flow unclaim`. `agent-flow <command> --help` explains
each. `agent-flow plan version` proposes the next release version; `agent-flow plan accept` only when the human
told you to. Setup (`init`, `app ...`) uses the human's own login: ask before running it.
