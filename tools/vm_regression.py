#!/usr/bin/env python3
"""Run the Stage 14 baseline shell and device checks in an isolated QEMU VM."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
BOOT_TIMEOUT_SECONDS = 45
COMMAND_TIMEOUT_SECONDS = 20
KEY_DELAY_SECONDS = 0.012


class RegressionFailure(RuntimeError):
    pass


class QmpMonitor:
    def __init__(self, socket_path: Path, process: subprocess.Popen,
                 qemu_log: Path) -> None:
        self.socket = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        deadline = time.monotonic() + 10
        while True:
            try:
                self.socket.connect(str(socket_path))
                break
            except (FileNotFoundError, ConnectionRefusedError):
                if process.poll() is not None:
                    details = read_log(qemu_log).strip()
                    raise RegressionFailure(
                        f"QEMU exited before opening its QMP monitor "
                        f"(status {process.returncode})"
                        + (f": {details}" if details else "")
                    )
                if time.monotonic() >= deadline:
                    details = read_log(qemu_log).strip()
                    raise RegressionFailure(
                        "QEMU QMP monitor did not become ready"
                        + (f": {details}" if details else "")
                    )
                time.sleep(0.05)
        self.socket.settimeout(3)
        self.reader = self.socket.makefile("rb")
        greeting = json.loads(self.reader.readline())
        if "QMP" not in greeting:
            raise RegressionFailure("QEMU did not send the expected QMP greeting")
        self.next_id = 1
        self.execute("qmp_capabilities")

    def execute(self, name: str, arguments: dict | None = None) -> dict:
        command_id = self.next_id
        self.next_id += 1
        command = {"execute": name, "id": command_id}
        if arguments is not None:
            command["arguments"] = arguments
        self.socket.sendall((json.dumps(command) + "\r\n").encode("ascii"))
        while True:
            response = json.loads(self.reader.readline())
            if response.get("id") != command_id:
                continue
            if "error" in response:
                raise RegressionFailure(
                    f"QMP command {name!r} failed: {response['error']}"
                )
            return response.get("return", {})

    def key(self, qcode: str, down: bool) -> None:
        self.execute(
            "input-send-event",
            {
                "events": [
                    {
                        "type": "key",
                        "data": {
                            "down": down,
                            "key": {"type": "qcode", "data": qcode},
                        },
                    }
                ]
            },
        )

    def type_text(self, text: str) -> None:
        keymap = {" ": "spc", ".": "dot", "-": "minus", "/": "slash"}
        for character in text:
            qcode = keymap.get(character, character)
            if not (
                qcode in {"spc", "dot", "minus", "slash"}
                or (len(qcode) == 1 and qcode.isascii() and qcode.isalnum())
            ):
                raise RegressionFailure(
                    f"Regression command contains unsupported key {character!r}"
                )
            self.key(qcode, True)
            time.sleep(KEY_DELAY_SECONDS)
            self.key(qcode, False)
            time.sleep(KEY_DELAY_SECONDS)
        self.key("ret", True)
        time.sleep(KEY_DELAY_SECONDS)
        self.key("ret", False)

    def close(self) -> None:
        try:
            self.reader.close()
        finally:
            self.socket.close()


def read_log(path: Path) -> str:
    try:
        return path.read_text(encoding="ascii", errors="replace").replace("\r", "")
    except FileNotFoundError:
        return ""


def wait_for_log(path: Path, marker: str, timeout: int) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        text = read_log(path)
        if marker in text:
            return text
        time.sleep(0.05)
    raise RegressionFailure(f"Timed out waiting for boot output: {marker!r}")


def run_command(qmp: QmpMonitor, log_path: Path, command: str,
                expected: tuple[str, ...]) -> None:
    before = len(read_log(log_path))
    qmp.type_text(command)
    deadline = time.monotonic() + COMMAND_TIMEOUT_SECONDS
    while time.monotonic() < deadline:
        current = read_log(log_path)
        output = current[before:]
        if "tinyos> " in output:
            missing = [marker for marker in expected if marker not in output]
            if missing:
                raise RegressionFailure(
                    f"Command {command!r} returned without expected output: "
                    + ", ".join(repr(marker) for marker in missing)
                    + f"\nOutput:\n{output}"
                )
            print(f"PASS {command}")
            return
        time.sleep(0.05)
    raise RegressionFailure(
        f"Timed out waiting for command {command!r} to return to the shell prompt"
    )


def build_qemu_command(qemu: str, iso: Path, disk: Path,
                       serial_log: Path, qmp_socket: Path) -> list[str]:
    return [
        qemu,
        "-machine", "pc,pcspk-audiodev=tinyos-audio",
        "-m", "128M",
        "-cpu", "qemu32",
        "-smp", "1",
        "-boot", "order=d",
        "-cdrom", str(iso),
        "-drive", f"file={disk},format=raw,if=ide,index=0,media=disk",
        "-netdev", "user,id=net0",
        "-device", "rtl8139,netdev=net0",
        "-audiodev", "none,id=tinyos-audio",
        "-display", "none",
        "-serial", f"file:{serial_log}",
        "-qmp", f"unix:{qmp_socket},server=on,wait=off",
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iso", type=Path, default=ROOT / "build" / "tinyos.iso")
    parser.add_argument(
        "--qemu", default=os.environ.get("QEMU", "qemu-system-i386"),
        help="QEMU executable (default: qemu-system-i386 or $QEMU)",
    )
    args = parser.parse_args()
    iso = args.iso.resolve()
    if not iso.is_file():
        print(f"FAIL boot ISO not found: {iso}", file=sys.stderr)
        return 2
    qemu = shutil.which(args.qemu)
    if qemu is None:
        print(f"FAIL QEMU executable not found: {args.qemu}", file=sys.stderr)
        return 2

    # Shared folders such as VirtualBox vboxsf may not support Unix sockets.
    # Keep the QMP socket, serial log, and disposable disk on local /tmp.
    work_dir = Path(tempfile.mkdtemp(prefix="tinyos-vm-regression-"))
    disk = work_dir / "regression-disk.img"
    serial_log = work_dir / "serial.log"
    qemu_log = work_dir / "qemu.log"
    qmp_socket = work_dir / "qmp.sock"
    process: subprocess.Popen | None = None
    qmp: QmpMonitor | None = None
    qemu_log_handle = None
    succeeded = False
    try:
        with disk.open("wb") as image:
            image.truncate(16 * 1024 * 1024)
        qemu_log_handle = qemu_log.open("wb")
        process = subprocess.Popen(
            build_qemu_command(qemu, iso, disk, serial_log, qmp_socket),
            stdin=subprocess.DEVNULL,
            stdout=qemu_log_handle,
            stderr=subprocess.STDOUT,
        )
        qmp = QmpMonitor(qmp_socket, process, qemu_log)
        wait_for_log(serial_log, "First boot: set an account password with passwd.",
                     BOOT_TIMEOUT_SECONDS)
        wait_for_log(serial_log, "tinyos> ", BOOT_TIMEOUT_SECONDS)

        cases = [
            ("help", ("Commands: help, about", "install hello|filedemo")),
            ("whoami", ("root uid=0 gid=0",)),
            ("pci", ("PCI functions found: 6", "vendor=0x10EC device=0x8139")),
            ("netinfo", ("Network adapter: RTL8139", "Controller: initialized")),
            ("ping 10.0.2.2", ("Reply from 10.0.2.2:",)),
            ("powerinfo", ("Power control: ACPI FADT found",)),
            ("audioinfo", ("Audio output: PC speaker",)),
            ("smpinfo", ("SMP status: disabled; only the bootstrap processor is started",)),
            ("mouseinfo", ("PS/2 mouse: ready",)),
            ("fbinfo", ("Framebuffer: valid RGB framebuffer",)),
            ("diskinfo", ("Primary IDE disk: ready", "Capacity: 16 MiB")),
            ("uptime", ("Uptime: ",)),
            ("heapcheck", ("Heap check passed:",)),
            ("heapdemo", ("Heap demo passed:",)),
            ("vmtest", ("VM test passed:",)),
            ("ring3demo", ("Ring 3 entry and TSS kernel-stack return passed.",)),
            ("syscalldemo", ("System-call checks passed:",)),
            ("usermemdemo", ("Protection demo passed:",)),
            ("elfdemo", ("ELF32 validation passed:",)),
            ("addrspacedemo", ("Address-space demo passed:",)),
            ("fsinfo", ("Format version: 6",)),
            ("fsbounds", ("Filesystem bounds demo passed:",)),
            ("install hello", ("Installed hello.elf in the persistent file store",)),
            ("run hello", ("Hello from the embedded TinyOS ELF app.",)),
            ("install filedemo", ("Installed filedemo.elf in the persistent file store",)),
            ("run filedemo", ("File API write/read succeeded.",)),
            ("cat api-demo.txt", ("File API write/read succeeded.",)),
            ("write m1-note baseline", ("Wrote 8 bytes to m1-note",)),
            ("cat m1-note", ("baseline",)),
            ("fscheck m1-note", ("Filesystem check passed:",)),
            ("fsck", ("Errors: 0", "Filesystem is clean.")),
            ("rm m1-note", ("Removed: m1-note",)),
            ("rm api-demo.txt", ("Removed: api-demo.txt",)),
            ("fsck", ("Errors: 0", "Filesystem is clean.")),
        ]
        for command, expected in cases:
            if process.poll() is not None:
                raise RegressionFailure(
                    f"QEMU exited unexpectedly with status {process.returncode}"
                )
            run_command(qmp, serial_log, command, expected)

        succeeded = True
        print(f"PASS VM regression suite ({len(cases)} shell checks)")
        return 0
    except (OSError, RegressionFailure, json.JSONDecodeError,
            socket.timeout) as error:
        print(f"FAIL {error}", file=sys.stderr)
        if serial_log.exists():
            tail = read_log(serial_log).splitlines()[-35:]
            if tail:
                print("--- last serial output ---", file=sys.stderr)
                print("\n".join(tail), file=sys.stderr)
        print(f"Diagnostic files kept at: {work_dir}", file=sys.stderr)
        return 1
    finally:
        if qmp is not None:
            qmp.close()
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if qemu_log_handle is not None:
            qemu_log_handle.close()
        if succeeded:
            shutil.rmtree(work_dir)


if __name__ == "__main__":
    raise SystemExit(main())
