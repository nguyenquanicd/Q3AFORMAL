# Q3AFORMAL Native Trace Inspector

This standalone Windows executable is an initial Rust debugger component. It opens an empty Win32 window with a resizable, read-only preview. Select an artifact with **Open** or **Ctrl+O**, or supply its path at launch.

```powershell
cargo build --offline --manifest-path rust/native-debug/Cargo.toml
.\rust\native-debug\target\debug\q3aformal-native-debug.exe
.\rust\native-debug\target\debug\q3aformal-native-debug.exe 'example.vcd'
.\rust\native-debug\target\debug\q3aformal-native-debug.exe 'trace.q3atrace'
.\rust\native-debug\target\debug\q3aformal-native-debug.exe 'example-bundle'
```

- A Value Change Dump (VCD) file uses the Rust waveform parser. The native canvas plots up to eight signals against their timestamps. **Previous** and **Next** page through samples, and **Zoom +** and **Zoom −** change the window around the current left edge. X uses orange dashed lines and Z uses teal dotted lines. The lower text view lists up to 40 signals and samples and displays up to 16 changes per sample.
- The indexed Q3ATRC reader plots the first eight signals in dictionary order and fetches values only for the current frame window. The canvas marks the reported candidate frame when the marker falls within the window. Direct `.q3atrace` files are opened read-only for seeking, and the inspector identifies them as external to an integrity check.
- A result bundle can be opened by directory at launch or by choosing its `manifest.json` in the file dialog. The inspector verifies the manifest and artifact digests, then prefers an indexed bounded witness, followed by an indexed induction witness. Older bundles with only a JSON witness open in the text preview. The inspector holds up to 32 MiB of verified indexed archive bytes to keep the reader tied to the digested contents. Streaming access through a locked, verified archive handle remains open.
- Other regularly stored files open as text or as a bounded hexadecimal preview. The inspector does not edit the input file.
- **Open project** opens a local directory in the tree pane. Expand directories to list their contents and select a source file to preview it beside the waveform. The tree skips links and reparse points. Project previews are capped at 2 MiB for text and 4 KiB for hexadecimal output.
- Opening a bundle with a source snapshot shows **Verified project snapshot** in the tree. It expands the RTL folder and opens files read-only from the bundle. The inspector checks the whole file against the bundle digest while retaining at most 2 MiB for preview.
- **F11** toggles fullscreen and **Esc** restores the window. Drag the divider between the waveform and preview to change their relative sizes.

## Qualification and integration

```powershell
cargo test --offline --manifest-path rust/native-debug/Cargo.toml
cargo clippy --offline --manifest-path rust/native-debug/Cargo.toml --all-targets -- -D warnings
.\rust\native-debug\target\debug\q3aformal-native-debug.exe --smoke 'example-bundle'
```

Hidden Windows tests exercise accelerator dispatch, divider dragging, project directory expansion, and selection of a Unicode-named source file. They also check the read-only control style, resize handling, and waveform drawing. The indexed test crosses a 256-frame block boundary, checks the leading value on the new page, and rejects a changed bundle artifact. The session smoke checks save and restore through the window's handlers and rejects identity differences even when the changed bundle passes integrity checks. Interactive dialog, visual, and keyboard acceptance remains open.

The Windows Rust front door exposes the inspector as `q3aformal-sourcecheck dev-gui-rust [file-or-bundle]`. **Open session** and **Save session** become available for eligible indexed BMC counterexample and cover bundles once the Rust verifier has replayed the witness, regenerated the saved query, and recompiled the archived source to the saved model. The verifier reuses the inspected bundle inventory and checks the artifacts it reads against that inventory. Open the same bundle in the inspector before importing a session JSON.

The codec reads schema 1 and 2 and saves schema 2 atomically. Opening a session restores its viewport, cursor, markers, trace selection, and radix. When the saved source is present in the snapshot, the inspector opens it and selects the saved line.

Click the waveform to move the frame cursor and focus a signal lane. The **Waveform** menu jumps to the witness, adds or removes a marker, advances to the next marker, cycles between hexadecimal, binary and unsigned decimal, and opens a signal picker. **Previous signal change** and **Next signal change** search the focused indexed signal, using the first selected signal when no lane has focus. Use the picker filter to narrow the list without dropping selections outside the filter. Applying the picker shows the selected signals in order, up to 16 per session.

Use **Save signal group** to name or replace the current selection. **Use signal group** restores its saved signal order. Use **Save session** to retain groups after closing the viewer. **Show signal source** opens the focused signal's declaration in the verified source snapshot when its location is available. **Jump to witness** returns to the archived assertion. Change navigation covers stored signal values. Synthetic sampling-event lanes remain open. Direct traces and other profile bundles are available for inspection without the session controls. The Rust branch's Windows `gui` command opens this viewer empty. Select **Open bundle** and choose `manifest.json`. Eligible witnesses load into the window. Other bundles open in the reference debugger. Linux and macOS use the offline debugger.

The Windows title and toolbar identify the native debugger. The toolbar draws the existing Q3AFORMAL bitmap at wider window sizes and hides it at narrower sizes to leave room for the file controls.
