# Updating FireTTY to a new PuTTY release

## Establish both baselines

FireTTY v0.2.0 development uses PuTTY `refs/tags/0.85`, commit
`a3cce3a48d4ab12e0fccb32998b9042d4f7c3ff1`. The `upstream` remote is
[Simon Tatham's PuTTY repository](https://git.tartarus.org/simon/putty.git).

1. Confirm the next tag and repository on the [release page](https://www.chiark.greenend.org.uk/~sgtatham/putty/latest.html).
   Verify the source archive's detached signature with an independently trusted
   [PuTTY release key](https://www.chiark.greenend.org.uk/~sgtatham/putty/keys.html).
   Compare the tagged sources with the signed archive, accounting for generated
   files. Record the resolved commit and archive SHA-256. The local 0.85 tag is
   lightweight.
2. Preserve the accepted FireTTY revision, working changes, untracked sources,
   tested EXE and hashes. Start an integration branch from a complete, reviewed
   FireTTY checkpoint.
3. Build the new upstream tag separately. Review `git diff 0.85 <new-tag>`,
   including the licence and build system. Merge the verified commit into the
   integration branch to retain both histories. Resolve conflicts hook by hook
   using the map below. Adapt or drop obsolete changes individually.

## Clean x64 builds

Run in x64 Developer PowerShell at each source root. Reference tools include
Visual Studio Build Tools 2026, MSVC 19.52, SDK 10.0.26100.0, Git, CMake 4.3.1,
Ninja 1.13.2 and Python 3.12. Set `$fork` to `$false` for pristine PuTTY.

```powershell
$fork = $true
$run = Join-Path $env:TEMP ('FireTTY\build-' + [guid]::NewGuid().ToString('N'))
$targets = @('putty', 'puttytel')
if ($fork) { $targets += 'firetty' }
foreach ($mode in 'Release','ASan') {
    $out = Join-Path $run $mode
    $flags = @()
    if ($mode -eq 'ASan') { $flags += '-DCMAKE_C_FLAGS=/fsanitize=address' }
    cmake -S . -B $out -G Ninja -DCMAKE_BUILD_TYPE=Release @flags
    if ($LASTEXITCODE) { throw "Configure $mode" }
    cmake --build $out --parallel 8 --target @targets
    if ($LASTEXITCODE) { throw "Build $mode" }
}
```

Compare clean upstream and fork-built PuTTY and PuTTYtel first. Then compare
FireTTY with its accepted predecessor at the same DPI. Inspect
`ninja -C <build> -t commands firetty` and `dumpbin /headers` and `/dependents`.
Check x64 GUI, warnings, private objects and absence of ASan imports from Release.

## Integration map

Private modules live in `windows/firetty/`. Hook paths start at the repository root.

| Area | FireTTY code | PuTTY hook | Review on upgrade |
|---|---|---|---|
| Targets | `FIRETTY_X64` and private `FIRETTY` definition | `windows/CMakeLists.txt`, `add_putty_gui` | Link private builds of `config.c` and Windows `dialog.c`, `controls.c`, `storage.c`, `jump-list.c` ahead of shared libraries. Keep `wintrust`, `crypt32` and `version` local to FireTTY. |
| Layout | `panel.h`, `folder.rc` | `config.c`, `windows/controls.c` `winctrl_layout`, `windows/dialog.c` `expand_config_window` | Keep logical Saved Sessions list, work-area caps on both axes and five buttons. Reserve 42 DLU for buttons. Grow startup and + by up to 18 × 89 DLU. |
| Tab frame | `frame.c`, `frame.h`, `notice.rc` | `windows/window.c`, `windows/win-gui-seat.h` | Keep a permanent network HWND. Route input to the focused view and delayed work to its original owner. Check Stop, Restart and destruction separately. Compile all users of the seat layout consistently per target. |
| Tab strip | `frame.c` | `windows/window.c` | Reserve space for + before testing overflow. Recheck the 4 logical pixel gap, native arrows, selection after resizing, hit testing and full Unicode tooltips. Restore the configured font before fitting a restored RESIZE_EITHER view. Check the initial title on a silent connection. |
| Profile identity | `tree.c`, `dialogs.h`, `frame.c` | `windows/putty.c`, `windows/dialog.c`, `windows/window.c` | Carry the loaded display name through startup, +, @, -load and Restart. Keep it independent of the window title, folder and serialized settings. Test identical addresses and duplicates. |
| Connection state | `frame.c` | `windows/window.c`, `ssh/mainchan.c`, `otherbackends/{raw,telnet,supdup,rlogin}.c` | Preserve the Seat session-start notification at connection success, after the Rlogin startup prompt or at SSH main channel confirmation. Check serial initialization separately. Ignore events for an old ID or generation. |
| Close confirmation | `close.c`, `notice.rc`, `frame.c` | `windows/CMakeLists.txt` | Keep the compact modeless dialog separate from detailed notices. Recheck the target generation or the full set before closing, retain backend warnings and default to Cancel. |
| Modeless dialogs | `dialogs.c`, `dialogs.h` | `windows/dialog.c` | Dispatch from the outer loop. Check generation before completing prompts. Preserve host trust decisions, log file warnings and independent Event Logs. |
| Prompt cancellation | `ft_cancel_prompt` | `putty.h`, `ssh/login1.c`, `ssh/transport2.c` | Rebuild every consumer of `SeatPromptResult`. Withdraw an outstanding answer when its caller goes away, including a proxy transport. Keep all protocol and trust decisions upstream. |
| Shared lifetime fixes | `windows/test/test_event_lifetime.c` | `timing.c`, `callback.c`, `windows/handle-wait.c`, `windows/platform.h`, `windows/handle-io.c`, `windows/serial.c`, `terminal/terminal.c` | Expire actual timer records, allow requeue, hold wait snapshots, release completed I/O and partial serial opens, and free the last selection on terminal destruction. Keep these shared objects free of private layout assumptions. |
| Lifetime | `tree.c` `firetree_attach`, `firetree_detach`, `firetree_message` | `windows/dialog.c` `do_config` and `do_reconfig`, `windows/platform.h` `winctrl_set_focus` | Distinguish both tree HWNDs. Rebuild mappings after panel switches. Keep Change Settings flat. |
| Storage | `store.c` `ft_session_load_checked`, `ft_session_save` | `settings.c`, `windows/storage.c`, `windows/utils/escape_registry_key.c` | Recheck escaping, code pages, case, Default aliases and partial writes. Keep GUID folders and escaped bindings in `HKCU\Software\FireTTY\Tree\v1`. Unknown schemas stay read-only. |
| CLI | `firetty_cleanup_option`, `firetty_special_session` | `windows/putty.c`, `cmdline.c` `cmdline_process_param`, `windows/window.c` | Verify operand counts with `need_save = -1`, GUI options, `&R`, `@` and file mappings before loading defaults. |
| Private data | `FireTTY.FireTTY`, `Software\FireTTY\Jumplist`, `%LOCALAPPDATA%\FireTTY.RND` | `windows/putty.c`, `windows/jump-list.c`, `windows/storage.c` | Recheck AppID, history side effects, seed paths and compile-time exclusion of PuTTY cleanup. |
| SFTP target | `profile.c` `ft_profile_read` | `conf.h`, `conf-enums.h`, `settings.c`, `utils/sessprep.c` `prepare_session` | Check raw SSH-2 mode, port, user, `ProxyMethod` and legacy `ProxyType`. Reject ambiguous routes, manual host keys and applicable CA constraints. |
| WinSCP launch | `winscp.c` `ft_winscp_offer` and `ft_winscp_start` | `windows/firetty/tree.c` `context_menu`, `sshpubk.c` | Revalidate signed executable, target, local PPK, defaults and site collisions. Check SFTP URL escaping and `CreateProcessW` quoting. Keep WinSCP trust independent. |
| Branding | `product.h.in`, `firetty.mft.in`, `firetty.rc` | `windows/putty-common.rc2`, `windows/dialog.c` `AboutProc` and `LicenceProc` | Update `FIRETTY_VERSION` in CMake separately from PuTTY attribution. Check one version resource, one manifest, Common Controls 6, DPI and licence text. Preserve `SSHVER`. |
| Icons | `firetty.rc`, `icons/firetty.ico`, `icons/firettycfg.ico` | `windows/putty-rc.h`, `windows/window.c` `wintw_draw_trust_sigil`, `windows/dialog.c` | Keep group 200 for the terminal and its trust mark, 201 for Configuration and CA. Preserve the private artwork and both upstream groups. |

## Reproduce the approved FireTTY icons

Variant F uses two computers and an amber bolt, with a wrench for settings.
The composition follows PuTTY 0.85 (`icons/mkicon.py` and `icons/mksvg.py`).
The new artwork and generator use the terms in `LICENCE`. Keep the upstream
credits. PuTTY and PuTTYtel continue to use `windows/putty.ico` and
`windows/puttycfg.ico`.

The normal build reads the two checked-in ICO files. To regenerate them
independently, run this from the source root on Windows x64 with .NET
Framework 4.8. The generator also exports SVGs and checks the frames with
Windows. Edit the C# geometry for changes across all sizes.

```powershell
$icons = 'windows\firetty\icons'
$out = Join-Path $env:TEMP ('FireTTY\icons-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out -ErrorAction Stop | Out-Null
$csc = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
& $csc /nologo /target:exe /platform:x64 /optimize+ /codepage:65001 /r:System.Drawing.dll "/out:$out\render.exe" "$icons\Art.cs" "$icons\Inspect.cs" "$icons\F.cs"
if ($LASTEXITCODE) { throw 'Compile icon generator' }
& "$out\render.exe" "$out\generated"
if ($LASTEXITCODE) { throw 'Render icons' }
foreach ($name in 'firetty.ico','firettycfg.ico') {
    $expected = (Get-FileHash -LiteralPath "$icons\$name" -Algorithm SHA256).Hash
    $actual = (Get-FileHash -LiteralPath "$out\generated\F\$name" -Algorithm SHA256).Hash
    if ($expected -ne $actual) { throw "Review generated $name" }
}
```

Compare every embedded frame against the corresponding ICO at 16, 20, 24,
32, 40, 48, 64, 128 and 256 px. Check both backgrounds, title bars, the
terminal class and the two-cell trust mark. Investigate GDI+ or renderer
differences before replacing either file.

## Minimum acceptance checks

Use fictional profiles in a disposable Windows account or redirect HKCU and
verify an isolation marker in every test process. Guard seed and shell writes
separately. Never exercise real cleanup. Check Open before entering a backend.

| Decisions | Required checks |
|---|---|
| D01, D02, D09, D10 | `firetty.exe`, About, keyboard and focus. Compare all panels. At 4K/150% expect 720 × 900 visible pixels and a 338 × 366 tree. Check Full HD at 100–200% and retain other upstream architectures. |
| D03–D06, D13–D18 | Test 24 profiles, five levels, refused sixth, empty-only deletion, global overwrite, Save As, no rename or folder moves. Verify the four menu items, label hit testing, Root, Move here, draft preservation, scroll across panels and expansion across restarts. |
| D07, D08 | Cross-test shared `Sessions`, `SshHostKeys` and `SshHostCAs` under `HKCU\Software\SimonTatham\PuTTY`. Test external recreation, stale windows, denied writes and damaged metadata. Move changes one binding. No import. |
| D11, D12, D19 | Obtain owner approval for artwork and each stage. Compare `LICENCE` and generated credits. Review the patch, new files, tests and rollback before owner acceptance. |

In an intercepted CLI harness, `-load "-cleanup"` must load the named session.
A standalone cleanup option must stop before any side effect. For WinSCP,
use a harmless argument receiver and verify IPv6, UTF-8 usernames, PPK paths
with spaces, stale menu targets and refusals. Real SFTP requires an isolated
server and independent host-key checks.

Build and run the ten standalone tests, `test/cryptsuite.py` with
`PUTTY_TESTCRYPT` pointing to the matching `testcrypt.exe`,
`test_unicode_norm` and `bidi_test` on both builds. Record test data, counts,
skips and changes since 0.85.

On Windows x64, also build and run `test_event_lifetime`. Use isolated
loopback sessions to check three independent streams plus a second window
before, during and after a 30-second + dialog. Close the first tab during
output. Exercise delayed system and local paste across Restart, background
prompts, 14 tabs in one row, all three exit policies, and 100 lifecycle
iterations under ASan. Verify that PuTTY and PuTTYtel retain a single view.

**Rollback.** Close the candidate and run the previous verified EXE.
Keep the shared sessions, trust data and FireTTY metadata intact. Before any
schema change, test backward compatibility and data recovery on copies.
