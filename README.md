# FireTTY v0.2.0

[Русский](README.ru.md) · Windows x64 · Independent fork of [PuTTY](https://www.chiark.greenend.org.uk/~sgtatham/putty/) 0.85

[Download firetty.exe](https://github.com/Hellfire-son/FireTTY/releases/download/v0.2.0/firetty.exe) · [ZIP with instructions and licence](https://github.com/Hellfire-son/FireTTY/releases/download/v0.2.0/FireTTY-v0.2.0-windows-x64.zip) · [SHA256SUMS.txt](https://github.com/Hellfire-son/FireTTY/releases/download/v0.2.0/SHA256SUMS.txt)

> **FireTTY and PuTTY share data under the same Windows account.**
> Both use the same saved sessions, **Default Settings**, accepted host keys and
> trusted host certificate authorities. Saving or deleting a session affects
> both clients. FireTTY stores its folder tree separately. No import is needed.

## Open three brokers in one window

1. Start `firetty.exe`. In **Configuration**, double-click your first saved
   session, for example `kafka-broker-01`.
2. Click **+** to open **Configuration** in the same window. Double-click
   `kafka-broker-02`. Repeat for `kafka-broker-03`.
3. Click the second tab. The blue line marks your selection. To paste a
   command into that session, right-click inside the terminal if the profile
   uses **Window → Selection → Compromise (Middle extends, Right pastes)**.

![FireTTY showing three terminal tabs with kafka-broker-02 selected](docs/images/firetty-v0.2.0-tabs.png)

*The second broker is active. The other two sessions keep running in the background.
All session names, hosts and output in these examples are fictional.*

FireTTY uses one process per window. Each tab has its own output, scrollback,
selection and **Event Log**. Input goes to the selected terminal. FireTTY
preserves the usual PuTTY keyboard shortcuts and does not broadcast commands.
**New Session** and **Duplicate Session** open separate windows.

## Read the tab strip

Tabs show saved session names without added numbers. A direct connection
shows its destination address. Tabs have a fixed width. Hover over a name
ending in an ellipsis to see it in full. Use the scroll arrows when the tabs
no longer fit. The **+** button follows the last tab or the arrows.

| Dot | Connection state |
|---|---|
| Grey | FireTTY is waiting to confirm the connection, for example during login or reconnection. |
| Green | FireTTY has confirmed the connection. The remote application may still be starting. |
| Red | The connection ended or failed and the tab remains open. |

Click **×** on a tab to close that session. With warnings enabled, the
confirmation shows the session name or, when closing a window with multiple
tabs, the number of sessions. **Cancel** has focus by default.

When a connection ends, **Session → Close window on exit** controls that tab.
**Always** closes it even on error, **Never** keeps it open, and **Only on clean exit** closes it after a normal exit. Select a disconnected tab and choose
**Restart Session** from the window menu to reconnect in place. Closing the
last tab closes the window.

## Run or update

The [v0.2.0 release](https://github.com/Hellfire-son/FireTTY/releases/tag/v0.2.0)
is unsigned. Before running it, compare the SHA-256 hash of your download
with the matching line in [SHA256SUMS.txt](https://github.com/Hellfire-son/FireTTY/releases/download/v0.2.0/SHA256SUMS.txt).
The PowerShell example checks the EXE. For the ZIP, use the archive name with
`Get-FileHash` and check the EXE signature after extraction.

```powershell
Get-FileHash .\firetty.exe -Algorithm SHA256
Get-AuthenticodeSignature .\firetty.exe
```

If you downloaded the ZIP, extract it after verification. To update from
v0.1.0, finish your sessions, close FireTTY and replace the old
`firetty.exe` with the new one. Saved profiles and defaults stay in place.

Double-click `firetty.exe` to start. No installer is needed. The executable
uses the Windows Universal CRT and the Microsoft Visual C++ x64 runtime
(`VCRUNTIME140.dll`).

## Organize saved sessions

![FireTTY Configuration showing the Kafka folder and the second broker’s saved settings](docs/images/firetty-v0.2.0-configuration.png)

*The larger Configuration window gives the Saved Sessions tree more room.*

At 4K and 150% scaling, the visible window grew from 679 × 847 to 720 × 900 px
and the tree from 297 × 313 to 338 × 366 px. Dimensions vary with scaling
and available screen space. Each profile controls the terminal size and
scrollback under **Window**.

Session names are unique across folders. **Save** under an existing name
replaces the settings and keeps the folder.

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
