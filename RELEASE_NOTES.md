# Release Notes

What changes for projects that use this fork, for each version. `doc/source/changelog.md` is the changelog of upstream.
The part of a version is added to the text of its release (see "Releases" in `FORK.md`), so each part needs this format:

- A heading with only the version, like `## v1.2.3`. No other headings of this level.
- In it, exactly one heading `### What Projects Must Change` with text below it: what can break a project, who is
  affected, how it was, how it is now, and what to do. If there is nothing, say so.
- Other headings (`###`) as needed, for example for new options and fixes.
- One line for each paragraph and each entry, however long: GitHub shows every line break in the text of a release.

## v0.2.1

This release has a finished addon to download: `voxel-tools-dw-0.2.1.zip`, to be unpacked in the root of a project. The file that ends in `.sha256` is its checksum. The addon has libraries for Windows (x86_64), Linux (x86_64, arm64) and Android (arm64, x86_64).

### What Projects Must Change

This list is not complete yet.

- **If you have another build of the addon in your project:** close the editor, and replace the folder `addons/zylann.voxel` as a whole, so no old files stay.
- **If you export to macOS or iOS:** the addon has no libraries for them. Build them yourself, and add them to `voxel.gdextension`.

## v0.2.0

### What Projects Must Change

This list is not complete yet.

- **If you use the GDExtension with Godot 4.5 or older:** update to Godot 4.6 or newer. `voxel.gdextension-release` named 4.4.1 as the oldest version, but the extension does not load in anything older than 4.6.
