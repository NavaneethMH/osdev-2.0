# Reporting TinyOS bugs

Use the **TinyOS bug report** form in the repository's Issues page. A complete report lets someone reproduce the issue without exposing personal data.

Include:

- TinyOS release tag or source commit.
- Host operating system and VM; name the profile used (`make serial-run`, `make compat-run`, or `make no-net-run`).
- Exact commands or input sequence, and whether the issue happens every time.
- What you expected and what happened instead.
- Relevant terminal/serial output or a screenshot with credentials and private data removed.
- For filesystem issues, whether it reproduces on a fresh disposable disk.

Never attach passwords, private files, or your normal `disk/tinyos.img`. Use `make recovery-run` and `disk/tinyos-recovery.img` to reproduce storage and recovery issues. For a boot failure, report the build command and include the last serial lines shown.
