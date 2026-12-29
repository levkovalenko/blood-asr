# Publishing Windows builds

## Preview

1. Review the source and GitHub Actions changes. Check the version in `package.blood`, the user guides and the signing disclosure. Use a clean commit on the default branch. Keep `SIGNPATH_ENABLED` unset for an unsigned preview.
2. Run `bash scripts/ci.sh` on Linux. For offline toolchain reuse, pass an absolute path to a directory containing the pinned archives named `blood.tgz` and `llvm.tar.xz`. Their hashes are always checked.
3. A pull request or push to `master` runs Linux tests and Windows metadata and launch tests. For unsigned builds the Windows worker uses Inno Setup 6 to build a per-user installer and checks the wizard, installation, shortcut, installed client and removal. Test the unsigned build on a clean Windows x64 machine with dummy credentials and a test endpoint. Verify microphone start, stop and cancel, the ASR preview, LLM failure, focus changes, files over five minutes, quiet mode, startup and removal. Record working set if reporting memory usage.
4. After review, push the matching tag, for example `v0.6.0`. The workflow prepares a draft prerelease with one downloadable file and the SHA-256 digest in the release notes. Unsigned previews attach BloodASR-Setup.exe. The separate signing workflow can sign the portable executable only, so signed drafts use a single portable ZIP with license notices. A tag itself is public. Artifacts from public CI runs may also be downloadable.
5. Review the draft, its policy links and the actual EXE before publishing. Retain the unsigned label for an unsigned release.
6. Download the public installer and compare its SHA-256 with the tested build. Only after the download is public, update `updates/windows-x64.txt` on master with the version number and the lowercase SHA-256 on separate lines. The updater expects `BloodASR-Setup.exe` on a matching version tag.

## SignPath Foundation application

Read the [conditions](https://signpath.org/terms) and [application](https://signpath.org/apply). Prepare the public project and download links, privacy policy, repository owner and contributor roles, and evidence of real use of **this client**. Use its own release statistics and independent discussions. Do not claim the upstream project's adoption. The maintainer supplies account details, makes the required decisions on data processing and conduct, and submits the form.

### Project links for the application

| Field | Public reference |
|---|---|
| Project name | BloodASR |
| Repository and homepage | [levkovalenko/blood-asr](https://github.com/levkovalenko/blood-asr) |
| Download page | [BloodASR v0.6.0, unsigned](https://github.com/levkovalenko/blood-asr/releases/tag/v0.6.0) |
| Build system | [GitHub Actions, verified preview build](https://github.com/levkovalenko/blood-asr/actions/runs/52600917695) |
| Privacy policy | [PRIVACY.md](https://github.com/levkovalenko/blood-asr/blob/master/PRIVACY.md) |
| License | [MIT](https://github.com/levkovalenko/blood-asr/blob/master/LICENSE) |
| Code signing policy | [Current status](https://github.com/levkovalenko/blood-asr#code-signing-policy) |

The 0.6.0 preview uses the BloodASR name. Its installer and client are both unsigned. Build logs document provenance. Provide separate evidence of adoption from genuine downloads and community feedback.

Suggested tagline for the form

> A native Windows tray client for dictation and long audio transcription using user-selected speech and text APIs.

Suggested description

> BloodASR handles microphone capture, file decoding, preview batches, optional transcript correction and text insertion. Users select the speech and language model servers. It is an independent native implementation built with Blood, C and C++. GitHub Actions builds a Windows x64 executable from source and verifies its product metadata.

## After acceptance only

- Verify MFA, trust roles and required reviewers, protect release tags and restrict the GitHub environment `signpath` to reviewed tags. Configure the [SignPath integration](https://docs.signpath.io/trusted-build-systems/github) for the repository with verifiable GitHub-hosted builds and mandatory human approval.
- In the SignPath project, restrict the default artifact configuration to a ZIP with exactly one `BloodASR.exe`, product `BloodASR`, and the reviewed release version. Confirm the Foundation's exact certificate subject and configure timestamping. Check `scripts/verify.ps1` against an approved result.
- Add the scoped submitter token to the protected environment as `SIGNPATH_API_TOKEN`. Set `SIGNPATH_ORGANIZATION_ID`, `SIGNPATH_PROJECT_SLUG` and `SIGNPATH_SIGNING_POLICY_SLUG` there. Keep secrets out of the repository and out of pull requests.
- Update the Code signing policy with the actual team roles, privacy link and the required attribution “Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org)”. Include the policy on the download page. Update both guides for the new version and expected signature.
- Set repository variable `SIGNPATH_ENABLED` to `true` for future tag pushes. Approval is manual. The job waits up to one hour. The Windows job checks the returned signature and product metadata before packaging. A failed signing run must not be relabeled as signed. Review the draft and publish only after verifying the actual download.
