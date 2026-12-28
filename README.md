# FireTTY v0.1.0

[Русский](README.ru.md) · Windows x64 · Independent fork of [PuTTY](https://www.chiark.greenend.org.uk/~sgtatham/putty/) 0.85

> **FireTTY and PuTTY share data under the same Windows account.**
> Both use the same saved sessions, **Default Settings**, accepted host keys and
> trusted host certificate authorities. No import is needed. Saving or deleting
> a session affects both programs. Names are unique across all folders.
> **Save** under an existing name replaces the settings and keeps the folder.

## Download and run

[Download firetty.exe](https://github.com/Hellfire-son/FireTTY/releases/download/v0.1.0/firetty.exe)
or [get the ZIP with instructions and licence](https://github.com/Hellfire-son/FireTTY/releases/download/v0.1.0/FireTTY-v0.1.0-windows-x64.zip).

![FireTTY Configuration with saved SSH sessions grouped by environment and region](docs/images/firetty-v0.1.0.png)

*The sessions and hostnames shown here are fictional.*

Extract the ZIP if you chose it, then double-click `firetty.exe`.
No installer is needed. The executable uses the Windows Universal CRT and the
Microsoft Visual C++ x64 runtime (`VCRUNTIME140.dll`).

The [v0.1.0 release](https://github.com/Hellfire-son/FireTTY/releases/tag/v0.1.0)
is unsigned. Before running it, check the file in PowerShell and compare its hash
with [SHA256SUMS.txt](https://github.com/Hellfire-son/FireTTY/releases/download/v0.1.0/SHA256SUMS.txt).

```powershell
Get-FileHash .\firetty.exe -Algorithm SHA256
Get-AuthenticodeSignature .\firetty.exe
```

## Organize saved sessions

1. In **Saved Sessions**, select **Default Settings** once. Click **New Folder**
   and name the folder `Work`. Select a folder to create a subfolder inside it.
2. Right-click a saved session and choose **Move to → Work**. Choose **Root**
   to move it back. For a folder with subfolders, choose **Move here** inside
   its submenu. Moving changes only the folder assignment.
3. Right-click a session and choose **Load** to edit its settings without
   connecting. **Open** starts a connection, as does double-clicking the session.

Folders can be five levels deep. Double-click a folder to expand or collapse it.
FireTTY remembers this state and keeps empty folders. **Del Folder** removes
only an empty folder.

PuTTY still shows a flat list. FireTTY stores the tree separately and links
sessions by name. Deleting a session in FireTTY clears that link. If you delete
and recreate a name in PuTTY, it may return to its old folder in FireTTY.
Removing the EXE leaves the shared data and FireTTY's local settings in place.

## Open with WinSCP

Install [WinSCP](https://winscp.net/) separately. Right-click a compatible
direct SSH-2 session and choose **Open with WinSCP** for SFTP. FireTTY uses the
saved session under the pointer. Unsaved edits in the form stay in the form.
It passes the host, port and, when applicable, user and local key file path.
WinSCP checks host trust independently and uses its own settings.

The command can be disabled if FireTTY cannot find a signed WinSCP installation
in a standard location or if the profile uses a proxy, a tunnel or an unsupported
protocol or key. WinSCP configuration overrides or a conflicting saved site can
also prevent launch.

## Build from source

From the repository root in an x64 Developer PowerShell with MSVC, Windows SDK,
CMake and Ninja, use a fresh build directory.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build --parallel 8 --target firetty
```

The result is `build\firetty.exe`. See [UPSTREAM.md](UPSTREAM.md) for the changes
to PuTTY and the [original PuTTY README](README) for upstream documentation.
PuTTY © 1997–2026 Simon Tatham. See [LICENCE](LICENCE) for all contributors and terms.
