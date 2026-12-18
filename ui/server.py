#!/usr/bin/env python3
"""
PrismCC++ Local Web Visualizer Server
Bridges the browser-based Compiler Workbench (ui/index.html) to ./prismcc and gcc.
Compatible with Python 3.6+.
"""

import http.server
import json
import os
import socketserver
import subprocess
import sys
import tempfile
import time
import urllib.parse

# Project paths resolved relative to this script so it works from any cwd.
ROOT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
UI_DIR = os.path.dirname(os.path.abspath(__file__))
PRISMCC_BIN = os.path.join(ROOT_DIR, "prismcc")
EXAMPLES_DIR = os.path.join(ROOT_DIR, "examples")
CONFIG_PATH = os.path.join(ROOT_DIR, "config", "team.json")
REPORT_SCRIPT = os.path.join(ROOT_DIR, "scripts", "generate_report_pack.py")
REPORT_MD = os.path.join(ROOT_DIR, "report_pack", "PrismCCpp_Report_Pack.md")


class PrismHandler(http.server.BaseHTTPRequestHandler):
    """HTTP request handler serving the workbench UI and compiler JSON API."""

    def log_message(self, fmt, *args):
        """Prefix standard request logs with the PrismCC++ UI tag."""
        sys.stderr.write("[PrismCC++ UI] %s - %s\n" % (self.address_string(), fmt % args))

    def _send_json(self, status, obj):
        """Serialize obj to UTF-8 JSON and send it with caching disabled."""
        body = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def _send_file(self, path, content_type):
        """Serve a static file from disk, or respond with 404 if missing."""
        if not os.path.isfile(path):
            self.send_error(404, "Not found")
            return
        with open(path, "rb") as f:
            data = f.read()
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        """Route GET requests for the workbench page, /api/info, and /api/example."""
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path

        # Serve the single-page workbench frontend.
        if path == "/" or path == "/index.html":
            self._send_file(os.path.join(UI_DIR, "index.html"), "text/html; charset=utf-8")
            return

        # GET /api/info: return team metadata and sorted list of bundled .cpp examples.
        if path == "/api/info":
            team = {}
            if os.path.isfile(CONFIG_PATH):
                with open(CONFIG_PATH, "r", encoding="utf-8") as f:
                    team = json.load(f)
            examples = []
            if os.path.isdir(EXAMPLES_DIR):
                examples = sorted([x for x in os.listdir(EXAMPLES_DIR) if x.endswith(".cpp")])
            self._send_json(200, {"team": team, "examples": examples})
            return

        # GET /api/example?name=<file>: return the source code of a single example.
        if path == "/api/example":
            qs = urllib.parse.parse_qs(parsed.query)
            # Strip directory components to prevent path traversal outside EXAMPLES_DIR.
            name = os.path.basename(qs.get("name", [""])[0])
            fpath = os.path.join(EXAMPLES_DIR, name)
            if not name or not os.path.isfile(fpath):
                self._send_json(404, {"error": "Example not found"})
                return
            with open(fpath, "r", encoding="utf-8") as f:
                code = f.read()
            self._send_json(200, {"name": name, "code": code})
            return

        self.send_error(404, "Endpoint not found")

    def do_POST(self):
        """Parse JSON POST bodies and dispatch /api/compile and /api/report."""
        parsed = urllib.parse.urlparse(self.path)
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length).decode("utf-8", errors="replace") if length > 0 else "{}"
        try:
            payload = json.loads(raw)
        except Exception:
            self._send_json(400, {"error": "Invalid JSON body"})
            return

        # POST /api/compile: invoke prismcc and optionally assemble, link, and execute.
        if parsed.path == "/api/compile":
            self._handle_compile(payload)
            return

        # POST /api/report: regenerate the 8-section CS424 report pack.
        if parsed.path == "/api/report":
            self._handle_report()
            return

        self.send_error(404, "Endpoint not found")

    def _handle_compile(self, payload):
        """Compile submitted source in an isolated temp dir, optionally running it natively."""
        if not os.path.isfile(PRISMCC_BIN):
            self._send_json(500, {"error": "prismcc binary not built. Run 'make' first."})
            return

        code = payload.get("code", "")
        opt = bool(payload.get("opt", True))
        do_run = bool(payload.get("run", True))
        stdin_data = payload.get("stdin", "")

        # Use a dedicated temporary directory so concurrent requests do not collide.
        tmpdir = tempfile.mkdtemp(prefix="prismcc_ui_")
        src_path = os.path.join(tmpdir, "program.cpp")
        asm_path = os.path.join(tmpdir, "program.s")
        bin_path = os.path.join(tmpdir, "program_bin")

        try:
            with open(src_path, "w", encoding="utf-8") as f:
                f.write(code)

            # Request full phase output as JSON; only write .s to disk when linking/running.
            cmd = [PRISMCC_BIN, src_path, "-O1" if opt else "-O0", "--json"]
            if do_run:
                cmd.extend(["-o", asm_path])

            t0 = time.time()
            proc = subprocess.Popen(
                cmd,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                universal_newlines=True,
                cwd=ROOT_DIR,
            )
            stdout_data, stderr_data = proc.communicate(timeout=10)
            compile_ms = round((time.time() - t0) * 1000.0, 2)

            try:
                result = json.loads(stdout_data)
            except Exception:
                self._send_json(500, {
                    "success": False,
                    "error": "Failed to parse compiler JSON output",
                    "raw_stdout": stdout_data,
                    "raw_stderr": stderr_data,
                })
                return

            result["compile_ms"] = compile_ms
            result["execution"] = None

            # Link the emitted x86-64 assembly with gcc (-no-pie matches non-PIC codegen)
            # and run the resulting binary with a 5-second timeout against infinite loops.
            if result.get("success") and do_run:
                link_proc = subprocess.Popen(
                    ["gcc", "-no-pie", asm_path, "-o", bin_path],
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    universal_newlines=True,
                )
                _, link_err = link_proc.communicate(timeout=10)
                if link_proc.returncode != 0:
                    result["execution"] = {
                        "ran": False,
                        "exit_code": link_proc.returncode,
                        "stdout": "",
                        "stderr": "gcc link error:\n" + link_err,
                        "exec_ms": 0.0,
                    }
                else:
                    rt0 = time.time()
                    run_proc = subprocess.Popen(
                        [bin_path],
                        stdin=subprocess.PIPE,
                        stdout=subprocess.PIPE,
                        stderr=subprocess.PIPE,
                        universal_newlines=True,
                    )
                    try:
                        run_out, run_err = run_proc.communicate(input=stdin_data, timeout=5)
                        exec_ms = round((time.time() - rt0) * 1000.0, 2)
                        result["execution"] = {
                            "ran": True,
                            "exit_code": run_proc.returncode,
                            "stdout": run_out,
                            "stderr": run_err,
                            "exec_ms": exec_ms,
                        }
                    except subprocess.TimeoutExpired:
                        run_proc.kill()
                        result["execution"] = {
                            "ran": False,
                            "exit_code": -1,
                            "stdout": "",
                            "stderr": "Execution timed out after 5 seconds.",
                            "exec_ms": 5000.0,
                        }

            self._send_json(200, result)
        except Exception as exc:
            self._send_json(500, {"success": False, "error": str(exc)})
        finally:
            # Best-effort cleanup of per-request build artifacts and temp directory.
            for p in (src_path, asm_path, bin_path):
                if os.path.exists(p):
                    try:
                        os.remove(p)
                    except OSError:
                        pass
            try:
                os.rmdir(tmpdir)
            except OSError:
                pass

    def _handle_report(self):
        """Run scripts/generate_report_pack.py and return the generated Markdown."""
        try:
            proc = subprocess.Popen(
                [sys.executable, REPORT_SCRIPT],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                universal_newlines=True,
                cwd=ROOT_DIR,
            )
            out, err = proc.communicate(timeout=30)
            if proc.returncode != 0:
                self._send_json(500, {"error": err or out})
                return
            md_content = ""
            if os.path.isfile(REPORT_MD):
                with open(REPORT_MD, "r", encoding="utf-8") as f:
                    md_content = f.read()
            self._send_json(200, {"ok": True, "log": out, "markdown": md_content})
        except Exception as exc:
            self._send_json(500, {"error": str(exc)})


class ReusableTCPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    """Multi-threaded HTTP server that reuses the socket immediately on restart."""
    allow_reuse_address = True


def main():
    """Bind the local workbench server on 127.0.0.1 using CLI arg, PRISMCC_PORT, or 8424."""
    port = int(os.environ.get("PRISMCC_PORT", "8424"))
    if len(sys.argv) > 1:
        port = int(sys.argv[1])
    server = ReusableTCPServer(("127.0.0.1", port), PrismHandler)
    print("PrismCC++ Web Visualizer Workbench running at http://127.0.0.1:%d" % port)
    sys.stdout.flush()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down PrismCC++ UI server.")
        server.shutdown()


if __name__ == "__main__":
    main()
