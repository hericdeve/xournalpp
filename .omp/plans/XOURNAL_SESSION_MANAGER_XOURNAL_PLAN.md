# Xournal++ Multi-Window Session Manager Implementation Plan

## Context
Xournal++ lacks built-in multi-document tabs or session restore. Users working with multiple notebooks across multiple windows (grouped via Hyprland) currently lose window/tab state when closing the application. This plan implements persistent session saving and restoration across multiple Xournal++ windows with zero external popups (no Zenity, no Rofi), providing in-app controls via Xournal++'s native Plugin menu, Hyprland keyboard shortcuts, Noctalia toast notifications, and a Vicinae-ready JSON CLI backend.

---

## Approach

### 1. Increase Xournal++ Metadata Cache Limit (C++ Source)
By default, `MetadataManager::getForFile` and `storeMetadata` in `src/core/control/settings/MetadataManager.cpp` purge metadata files older than the most recent 20 entries. To guarantee that page and zoom positions are preserved across multiple sessions with dozens of notebooks, raise the limit:
- Target file: `src/core/control/settings/MetadataManager.cpp`
- In `MetadataManager::getForFile`: change loop bound `for (size_t i = 20; i < files.size(); i++)` from `20` to `200`.
- In `MetadataManager::storeMetadata`: verify loadList sorting and ensure no hardcoded 20-file cap truncates entries.
- Build and reinstall via `cmake --build build --target install -j$(nproc)`.

### 2. Implement Headless Orchestrator CLI (`~/.local/bin/xournal-session`)
Create a single executable shell script `~/.local/bin/xournal-session` (`chmod +x`):
- **Notification pipeline**: Use `qs -c noctalia-shell ipc call toast send "{\"title\": \"...\", \"body\": \"...\"}"` when available; fallback to `notify-send -a "Xournal++ Sessions"`.
- **3-Tier Path Resolution**:
  1. `$XDG_RUNTIME_DIR/xournalpp-sessions/pids/<pid>` written directly by the Lua plugin.
  2. `/proc/<pid>/cmdline` inspection for `.xopp`, `.xoj`, `.pdf` arguments.
  3. Window title extraction matched against `~/.local/state/xournalpp/metadata/*.metadata`.
- **Hyprland Tab-Order Preservation**:
  - Run `hyprctl clients -j`.
  - Filter for `class` matching `^(xournal|xournalpp|com\.github\.xournalpp\.xournalpp)$`.
  - Extract `.grouped` array order or `.address` order so restoring tabs spawns in exact visual left-to-right tab sequence.
- **Commands**:
  - `dump`: Outputs resolved document paths in Hyprland tab order.
  - `save [name]`: Saves active list to `~/.config/xournalpp/sessions/<name>.session` (defaults to active session name or `last.session`). Writes `.last_named` tracker.
  - `save-auto`: Inspects first document's path. If matching `/Disciplinas/([^/]+)/`, uses subject name; otherwise parent directory name. Saves session automatically.
  - `restore [name] [--reuse-pid <pid>]`: Reads `<name>.session`. If `--reuse-pid` is supplied, outputs first file path for the invoking instance to open via `app.openFile()`, then spawns subsequent files with `0.1s` delays so Hyprland's `group = "set always"` groups them into Workspace 4 tabs.
  - `delete <name>`: Deletes `<name>.session`.
  - `close-all`: Auto-saves `last` and the active named session, then triggers `hyprctl dispatch closewindow` on each Xournal window.
  - `list [--json|--names]`: Plain text summary, `--names` for plugin registration, or `--json` array containing `name`, `is_active`, `count`, `mtime`, and `files` for Vicinae.

### 3. Create Native Menu Bar Plugin (`SessionManager`)
Create `~/.config/xournalpp/plugins/SessionManager/`:
- `plugin.ini`:
  - `[about] author=Hericles`, `description=Multi-Window Session Manager`, `version=1.0`
  - `[default] enabled=true`
  - `[plugin] mainfile=main.lua`
- `main.lua`:
  - `sync_pid_state()`: Reads `/proc/self/stat` for own PID. Queries `app.getDocumentStructure()` for `xoppFilename` or `pdfBackgroundFilename`. Writes path to `$XDG_RUNTIME_DIR/xournalpp-sessions/pids/<pid>`.
  - In `initUi()`:
    - Registers static actions via `app.registerUi`:
      - `Session: Update Active Session` (`<Control><Shift>s`) -> calls `xournal-session save`
      - `Session: Save as Subject Folder Name` (`<Control><Alt>s`) -> calls `xournal-session save-auto`
      - `Session: Restore Last Session` (`<Control><Shift>r`) -> restores `last`
      - `Session: Save & Close All Windows` (`<Control><Shift>w`) -> calls `xournal-session close-all`
    - Queries `xournal-session list --names`. Dynamically iterates saved sessions and registers:
      - `Session Restore: [<Name>]` -> calls restore (reusing window if empty)
      - `Session Overwrite: [<Name>]` -> saves current layout over `<Name>`

### 4. Wire Hyprland Keybinds (Chezmoi Integrated)
In `~/.config/hypr/config.d/keybinds.lua` and `~/.local/share/chezmoi/dot_config/exact_hypr/exact_config.d/keybinds.lua`:
- Add headless bindings under quick actions:
  ```lua
  hl.bind(mod .. " + ALT + S", hl.dsp.exec_cmd(hl.local_bin .. "/xournal-session save"), { description = "Xournal++: Update active session" })
  hl.bind(mod .. " + ALT + A", hl.dsp.exec_cmd(hl.local_bin .. "/xournal-session save-auto"), { description = "Xournal++: Save session by Subject folder" })
  hl.bind(mod .. " + ALT + R", hl.dsp.exec_cmd(hl.local_bin .. "/xournal-session restore last"), { description = "Xournal++: Restore last session" })
  hl.bind(mod .. " + ALT + W", hl.dsp.exec_cmd(hl.local_bin .. "/xournal-session close-all"), { description = "Xournal++: Save & close all tabs" })
  ```
- Reload Hyprland with `hyprctl reload`.

---

## Critical Files & Anchors
1. `src/core/control/settings/MetadataManager.cpp`: line 185 (raise 20 to 200).
2. `~/.local/bin/xournal-session`: new executable orchestrator script.
3. `~/.config/xournalpp/plugins/SessionManager/plugin.ini`: new plugin descriptor.
4. `~/.config/xournalpp/plugins/SessionManager/main.lua`: new plugin UI and PID tracker.
5. `~/.config/hypr/config.d/keybinds.lua` & chezmoi copy: global shortcut bindings.

---

## Verification
1. **Metadata Limit**: Run `grep -n "200" src/core/control/settings/MetadataManager.cpp` and verify compile succeeds (`ninja` or `cmake --build build`).
2. **CLI Orchestration**:
   - Run `xournal-session dump` with existing windows open: verify tab-ordered file list output.
   - Run `xournal-session save-auto`: verify toast arrives and `~/.config/xournalpp/sessions/Eletrônica II.session` is written.
   - Run `xournal-session list --json | jq .`: verify valid JSON schema with `name`, `count`, and `files`.
3. **In-App Menu**:
   - Launch `xournalpp`: inspect `Plugin` menu for `Session: Update Active Session`, `Session Restore: [Eletrônica II]`, etc.
   - Trigger `Session Restore: [Eletrônica II]` from a fresh window: verify all tabs load into Hyprland Workspace 4 group in visual order.
4. **Hyprland Keybinds**:
   - Run `hyprctl reload && hyprctl configerrors`: verify 0 errors.
   - Press `Super + Alt + S`: verify toast notification confirms session saved.
