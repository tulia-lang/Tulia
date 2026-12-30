# Releasing Tulia

Tulia uses one version number (`MAJOR.MINOR.PATCH`) for the compiler, the language, and the standard library (`std`). Before `1.0.0`, any `0.x` release may contain breaking changes, and `CHANGELOG.md` explains how to adapt.

## Release Archives

The `.github/workflows/release.yml` workflow builds relocatable Linux archives for `x86_64-linux-gnu` (`ubuntu-26.04`) and `aarch64-linux-gnu` (`ubuntu-26.04-arm`), tests each one in a clean container with `scripts/check_release.sh`, generates SHA-256 checksums, and uploads everything to a **draft** GitHub Release.

- **Everything included**: with `TULIA_BUNDLE_LIBRARIES=ON`, `cmake --install` puts `libLLVM` and every library that it needs (`libedit`, `libffi`, `libxml2`, `libzstd`, and others) into `lib/tulia`, and sets their search paths with `patchelf`. Only glibc, `libstdc++`, and `libgcc_s` come from the system: glibc cannot be moved, and the other two belong to the C++ compiler that links programs. `scripts/check_release.sh <archive>` fails when anything else does.
- **Bundled `libLLVM.so` vs static LLVM**: on Ubuntu 26.04, `libLLVM.so.21.1` is 133 MiB uncompressed (41.1 MiB gzipped). The static LLVM component archives total 170.7 MiB raw for `native` (72 archives) and 306.5 MiB raw for `all-targets` (180 archives), and `llvm-config-21 --link-static` also pulls in `libPolly.a`/`libPollyISL.a` (`libpolly-21-dev`) and `libzstd-dev`. Release archives therefore bundle the shared library. `TULIA_STATIC_LLVM=ON` remains available for builds against a static LLVM toolchain.
- **Minimum glibc**: archives inherit the glibc of the runner that built them (currently Ubuntu 26.04 / glibc `2.43`). Moving the workflow to an older supported base image lowers the minimum glibc. Update `README.md` whenever the runner base changes.
- **Licences**: `scripts/package_release.sh` copies Tulia's `LICENSE` and the licence of the package of every bundled library into `share/doc/tulia/licenses/`.
- **System linker**: `tulia build` and `tulia run` still require a system C++ linker (`clang++` or `g++`). Document this anywhere downloads are listed.

## Checklist

Run these steps in order for each release (for example `0.1.0`):

1. **Confirm the verification gate is green on `main`**:
   - All `checks.yml` jobs pass on the release commit.
   - `full.yml` (including GCC sanitizers and ARM64) passes on the release commit.
   - Instruction counts pass against the baseline.
   - Run a trial draft build via `gh workflow run release.yml -f tag=vX.Y.Z-draft` if anything in packaging changed.
2. **Prepare the release PR**:
   - Confirm `project(tulia VERSION X.Y.Z)` in `CMakeLists.txt` (the single source of truth for `TULIA_VERSION`).
   - Move entries from `## Unreleased` in `CHANGELOG.md` into `## X.Y.Z` with `New`, `Changed`, and `Fixed` subsections and any migration notes.
   - Confirm `README.md` matches the release status and minimum glibc printed by `scripts/package_release.sh`.
   - Confirm `tulia --version` and `tulia -vV` output cleanly.
   - Run `PARTS="style files docs" mise run ci`, merge the release PR, and pull `main`.
3. **Create and push a signed tag** (only with maintainer approval):

   ```bash
   git tag -s vX.Y.Z -m "Tulia X.Y.Z"
   git push origin vX.Y.Z
   ```

4. **Verify the draft GitHub Release**:
   - Wait for `.github/workflows/release.yml` to finish uploading both archives (`x86_64-linux-gnu` and `aarch64-linux-gnu`) and `SHA256SUMS.txt` into the draft release.
   - Download the archives, verify `sha256sum -c SHA256SUMS.txt`, run `scripts/check_release.sh` on the one for your processor (the workflow has done so for both), verify `tulia --version` prints `tulia X.Y.Z`, and read the draft page as a user would.
   - Paste the release highlights from `CHANGELOG.md` and the exact minimum glibc into the release notes, then publish the draft release.
5. **Close the milestone**: close the corresponding `X.Y` milestone on GitHub once all milestone issues are closed.
6. **Update sibling repositories**:
   - Update `TULIA_VERSION` in `tulia-lsp`, `tree-sitter-tulia`, and `highlightjs-tulia` to the new release tag, verify their checks pass, and raise their versions.
   - Verify `tulia-lsp`'s `editors/vscode/schemas/tulia.toml.schema.json` matches the manifest keys of this release.
7. **Prepare the next cycle**: ensure `CHANGELOG.md` has an empty `## Unreleased` section and bump `CMakeLists.txt` when starting the next `0.x` release line.
