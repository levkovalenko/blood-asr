# Privacy policy for BloodASR

BloodASR was called OpenWhispr Lite through version 0.2.1. The Windows settings and startup identifiers below keep their original names for compatibility.

The Windows app has no remote analytics, update checks, advertising, project account or default server. You choose the servers and control when to use them. A server may be on your PC, your private network or the internet. Its operator controls logging, processing and retention. Check the operator’s policy before sending anyone’s voice or confidential information.

## Requests you initiate

- **Load models** sends a GET request to the selected server with its configured credentials. No audio is needed.
- **Microphone check** measures the selected input for up to five seconds locally without uploading or saving the audio.
- **Dictation** starts with the dictation hotkey or the record button. During recording, a red microphone replaces the mouth in the tray. If preview is active, the app sends short audio batches during recording. Stopping sends the complete recording for a final transcription. Quiet mode suppresses previews and their requests. Canceling cannot recall data already transmitted.
- **File transcription** sends decoded audio in batches of up to a minute to the speech server. The first audio track is used. Video frames and the original file path are not sent as part of the audio request.
- **Optional correction** sends the transcript and a correction instruction to the selected language model, once per dictation or file batch. This server receives text. It can be different from the speech server.

Each service receives the selected model name, a bearer token if configured, and ordinary connection metadata such as the client IP address. Speech requests can include a language code. Use HTTPS. Allowing HTTP for a service explicitly permits sending its data and key in clear text. The client does not follow redirects.

## On the PC

- Settings and keys use Windows Credential Manager under `OpenWhisprLite/remote-v1` and `OpenWhisprLite/editor-v1`. Programs running as your Windows user may have access to those entries.
- The client buffers microphone audio in memory. It keeps the latest successful dictation and raw transcript available until replacement or exit. Text you insert or copy may persist in the receiving application or in clipboard history and sync.
- Each final dictation replaces the Windows clipboard contents. With automatic paste enabled, the client sends Ctrl + V to the field focused at stop if the same control still has focus.
- Local history is enabled by default, including on upgrade. Up to 200 final transcripts, duration, type and completion times are stored under `%LOCALAPPDATA%\BloodASR\History` with Windows user-scoped DPAPI. Software running as the same user may read them. Word counts and statistics are computed locally. Disable new entries in settings. Clear previously stored history separately. The microphone audio is never saved by the client.
- The selected microphone name and shortcut are stored under `HKCU\Software\BloodASR`. Ordinary shortcuts use RegisterHotKey. Choosing a modifier-only shortcut enables a Windows keyboard hook to recognize modifier taps and reject combinations involving other keys. It neither records keystrokes nor blocks typing. Switching to a regular shortcut removes the hook.
- File transcription saves unencrypted UTF-8 text at your chosen destination. Correction also creates a sibling `.asr.txt` file. Canceling leaves completed output on disk.
- Optional startup adds `OpenWhisprLite` to the current user’s Windows Run registry key. It does not start recording.
- The client overwrites `%LOCALAPPDATA%\BloodASR\startup.log` with the local timestamp, startup stage and Windows status code. The adjacent dictation.log holds the most recent attempt, including uptime, stages, microphone duration, numeric device and network status and delivery result. Neither file includes audio, text, key values, URLs or credentials.

## Removal

Choose «Очистить всё» in the history screen to remove stored entries. Disable startup, save settings and exit from the tray. Uninstalling alone preserves credentials, shortcut preferences and history. Delete both credentials in Windows Credential Manager and delete both diagnostic logs. Uninstall BloodASR in Windows Settings or remove the portable folder. Delete any output files and clipboard history you no longer want. Ask the relevant server operator about copies stored remotely. Avoid posting private recordings, transcripts, server addresses or credentials in public issues.
