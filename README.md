<img src="assets/BloodASR.png" width="100" alt="BloodASR">

# BloodASR

**Windows x64 · Russian interface · Preview 0.2.3**

[Previous build · OpenWhispr Lite 0.2.1 (unsigned ZIP)](https://github.com/levkovalenko/blood-asr/releases/download/v0.2.1/OpenWhisprLite-0.2.1-win-x64-unsigned.zip) · [SHA-256](https://github.com/levkovalenko/blood-asr/releases/download/v0.2.1/OpenWhisprLite-0.2.1-win-x64-unsigned.zip.sha256) · [Release notes](https://github.com/levkovalenko/blood-asr/releases/tag/v0.2.1)

[![Windows x64](https://github.com/levkovalenko/blood-asr/actions/workflows/windows.yml/badge.svg?branch=master)](https://github.com/levkovalenko/blood-asr/actions/workflows/windows.yml)

[Руководство на русском](README.ru.md) · [Privacy policy](PRIVACY.md) · [Code signing policy](#code-signing-policy) · [MIT](LICENSE)

Dictate into a text field or transcribe a long recording with your own OpenAI-compatible servers. The app runs in the Windows tray. It uses a Blood core, Win32 controls and Windows Media Foundation. No model weights, Python interpreter or browser runtime are needed on the client.

This is an independent implementation of the [remote dictation workflow](https://github.com/levkovalenko/openwhispr/tree/e46c1a18acb55ee930f775cf5b418fd9453c01bb). It is not an official release of OpenWhispr.

## Upgrading from OpenWhispr Lite

Version 0.2.2 introduced the name **BloodASR** and the executable `BloodASR.exe`. The previous 0.2.1 download above still contains `OpenWhisprLite.exe`. Quit the old tray app before starting BloodASR. The stored endpoints and keys are shared across versions. If login startup is enabled, open settings in BloodASR and save once to point Windows to the new EXE.

## Getting started

1. On Windows 10 or 11 x64, build from source or open a successful [Windows x64 run](https://github.com/levkovalenko/blood-asr/actions/workflows/windows.yml?query=branch%3Amaster). Download the `windows-x64-unsigned` artifact and extract it. Verify the SHA-256 of your download. Run `BloodASR-Setup-0.2.3-win-x64-unsigned.exe` for a per-user installation with a Start menu shortcut. For portable use, extract the inner ZIP and run `BloodASR.exe`. Manual launch opens settings even when a configured client is idle in the tray. Preview 0.2.3 is **unsigned**. Respect Windows security warnings and your organization's application policy.
2. In the left panel, enter your speech API base URL, such as `https://asr.example.org/v1`. Enter a bearer key if needed, then select **Загрузить** to list models or type a model ID. Use the actual ID served by your endpoint. Set the language or leave it empty for detection.
3. For optional correction, configure the language model on the right and enable **Исправлять текст с помощью LLM**. The speech server receives audio. The correction server receives text. Review names and numbers before using the result.
4. Save settings, focus a text field and press **Ctrl + Alt + Space** to start and stop. During recording, the mouth in the tray changes to a white microphone on red. Use **Esc** when available or cancel from the tray. The microphone limit is five minutes.
5. For longer audio, right-click the tray icon, choose **Расшифровать файл…** and select a new TXT path. The app cuts near pauses in batches of up to a minute and displays progress. If correction is enabled, it also saves the raw transcript to `.asr.txt`. A failed correction keeps the original text. Canceling preserves the completed part.

Optional preview sends short audio batches during dictation, then the whole recording is sent again for the final transcript. Quiet mode suppresses the panel and preview requests. Login startup is opt-in. The tray menu shows current and peak process working set.

| Service | API | When used |
|---|---|---|
| Speech recognition | `POST /v1/audio/transcriptions` | Preview, final dictation and file batches |
| Correction | `POST /v1/chat/completions` | Final dictation and each file batch, when enabled |
| Model list | `GET /v1/models` | On demand, for the selected service |

## Code signing policy

The 0.2.3 preview has no Authenticode signature or verified publisher. The project has not received approval from SignPath Foundation. A checksum can detect a damaged download. Anyone able to replace both the file and its checksum could still substitute a different build.

The repository owner reviews outside contributions and release drafts. Signing is disabled by default. If enabled for a future release, only a version tag can trigger an approval request. A failed request or an unexpected signer blocks the signed package. See the [privacy policy](PRIVACY.md).

Verify the ZIP and extracted file in PowerShell, replacing the example names if needed.

```powershell
$zip = 'BloodASR-0.2.3-win-x64-unsigned.zip'
(Get-FileHash $zip -Algorithm SHA256).Hash
Get-AuthenticodeSignature ".\$($zip -replace '\.zip$','')\BloodASR.exe" |
  Format-List Status, SignerCertificate
```

Compare the first value with the release's `.zip.sha256`. For this preview, the expected status is `NotSigned`.

## Build and test

On x86-64 Ubuntu 24.04 or WSL2 with a recent CPU, run the following in the repository root. The script downloads the pinned Blood and LLVM-MinGW archives, verifies their SHA-256 hashes, builds the EXE, runs tests and packages an unsigned ZIP under `dist/`.

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends clang-19 libcurl4-openssl-dev build-essential curl ca-certificates xz-utils python3
bash scripts/ci.sh
```

With a preinstalled toolchain, see [manual build steps](README.ru.md#сборка-и-проверки). The Linux integration test uses synthetic audio and a loopback server. It exercises batching, retries, cancellation and LLM fallback. Windows CI verifies the setup wizard, installation, Start menu shortcut, settings on launch and relaunch, and removal. Microphone capture, hotkeys, codecs, login startup and RAM use need testing on a desktop.

## License

The source is available under the [MIT License](LICENSE), including the original OpenWhispr notice. Binary packages include runtime notices in `licenses/`. The app does not bundle model weights or grant rights to hosted services.
