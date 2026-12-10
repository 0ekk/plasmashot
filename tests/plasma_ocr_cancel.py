"""Revoke an installed Plasma editor while its real Paddle API worker awaits a response."""

import base64
import contextlib
import json
import os
import select
import signal
import socket
import time
from pathlib import Path


def children(pid):
    # The supervisor is spawned by the OCR thread, not the editor's main thread.
    return [int(child) for path in Path(f"/proc/{pid}/task").glob("*/children")
            for child in path.read_text().split()]


def run_cancel(config, open_preview, activate_ocr, unload):
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    saved = config.read_bytes() if config.exists() else None
    with socket.create_server(("127.0.0.1", 0)) as server, contextlib.ExitStack() as stack:
        server.settimeout(8)
        try:
            config.write_text("[OCR]\nocr_mode=text_layer\nocr_engine=paddleocr\nocr_timeout=120\n"
                              f"ocr_api_url=http://127.0.0.1:{server.getsockname()[1]}/layout-parsing\n")
            pointer = open_preview()
            editor = pointer.pid
            if select.select([server], [], [], 0.75)[0]:
                raise RuntimeError("Opening the preview contacted the configured OCR endpoint")
            activate_ocr(pointer)
            client, _ = server.accept()
            stack.enter_context(client)
            client.settimeout(5)
            stream = stack.enter_context(client.makefile("rb"))
            if not stream.readline(256).startswith(b"POST /layout-parsing HTTP/1."):
                raise RuntimeError("Expected a live request from the installed OCR adapter")
        finally:
            if saved is None:
                config.unlink(missing_ok=True)
            else:
                config.write_bytes(saved)

        # Keep the socket open without replying. Both forms of the synthetic screenshot
        # must still exist, and the isolated editor's entire transport group must be alive.
        [body] = runtime.glob("hyprcapture-ocr-*/request.json")
        [png] = [p for base in (Path("/dev/shm"), Path("/tmp"))
                 for p in (base / f"hyprcapture-{os.geteuid()}").glob(f"ocr-{editor}-*.png")]
        stack.callback(png.unlink, missing_ok=True)  # Do not leak the fixture's input even on regression.
        pixels = png.read_bytes()
        if (not pixels.startswith(b"\x89PNG\r\n\x1a\n") or
                base64.b64decode(json.loads(body.read_bytes())["file"], validate=True) != pixels or
                any(path.stat().st_mode & 0o077 for path in (png, body, body.parent))):
            raise RuntimeError("Expected the same private PNG in the input and live Paddle request")
        [(supervisor, curl)] = [(parent, child) for parent in children(editor) for child in children(parent)
                                if Path(f"/proc/{child}/exe").resolve().name == "curl" and os.getpgid(child) == parent]
        watchers = []
        for pid in (editor, supervisor, curl):
            fd = os.pidfd_open(pid)
            stack.callback(os.close, fd)
            poll = select.poll()
            poll.register(fd, select.POLLIN)
            if poll.poll(0):
                raise RuntimeError(f"Process {pid} exited before revocation")
            watchers.append((fd, poll))
        # Don't let a fast editor win a race with the old immediate SIGKILL. Unload
        # must return while the stopped editor is still alive, without waiting for it.
        editor_fd, editor_exit = watchers[0]
        signal.pidfd_send_signal(editor_fd, signal.SIGSTOP)
        try:
            deadline = time.monotonic() + 3
            while Path(f"/proc/{editor}/status").read_text().split("State:")[1].split()[0] != "T":
                if time.monotonic() >= deadline:
                    raise RuntimeError("Could not pause the fixture editor before unload")
                time.sleep(0.01)
            unload()
            if editor_exit.poll(0):
                raise RuntimeError("Effect unload killed the editor before it could clean up OCR")
        finally:
            with contextlib.suppress(ProcessLookupError):
                signal.pidfd_send_signal(editor_fd, signal.SIGCONT)
        if not all(poll.poll(5000) for _, poll in watchers):
            raise RuntimeError("Unloading the effect left an OCR process running")
        if png.exists() or body.parent.exists():
            raise RuntimeError("Unloading the effect left private OCR data behind")
        print("PASS: effect unload cancelled live OCR, the editor and worker group exited; "
              "both the private PNG and Paddle request directory were removed")
