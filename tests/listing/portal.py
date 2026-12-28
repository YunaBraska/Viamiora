"""Use the session test's HTTPS server. Never read a real portal or account."""
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

if os.getenv("RUNNER_ENVIRONMENT") != "github-hosted" or os.getenv("GITHUB_ACTIONS") != "true":
    sys.exit("Requires a disposable hosted runner.")

app = Path("build-listing/product/viamiora.app/Contents/MacOS/viamiora").resolve()
out = Path("build-listing/images").resolve()
out.mkdir()
now = datetime.now(timezone.utc).replace(second=0, microsecond=0)
meetings = []
for index, (title, offset) in enumerate([
        ("Studio check-in", -10), ("Design review", 60), ("Project planning", 180),
        ("Accessibility workshop", 1440), ("Team retrospective", 2880)]):
    start = now + timedelta(minutes=offset)
    meetings.append(dict(id=321+index, title=title, ts_start=start.isoformat(),
                         ts_stop=(start + timedelta(minutes=45)).isoformat(), url=f"/meeting/{321+index}/"))

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "listing.json").write_text(json.dumps(meetings))
    # Match PortalSessionTest: Qt on macOS needs a trusted CA and a separate TLS leaf.
    ca, ca_key = root / "ca.pem", root / "ca.key"
    cert, key = root / "localhost.pem", root / "localhost.key"
    request, extensions = root / "localhost.csr", root / "localhost.ext"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=Viamiora Local Test CA", "-addext", "basicConstraints=critical,CA:TRUE",
                    "-addext", "keyUsage=critical,keyCertSign,cRLSign", "-keyout", ca_key, "-out", ca], check=True)
    subprocess.run(["openssl", "req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=127.0.0.1",
                    "-keyout", key, "-out", request], check=True)
    extensions.write_text("subjectAltName=IP:127.0.0.1\nbasicConstraints=critical,CA:FALSE\n"
                          "keyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\n")
    subprocess.run(["openssl", "x509", "-req", "-in", request, "-CA", ca, "-CAkey", ca_key,
                    "-CAcreateserial", "-out", cert, "-days", "1", "-extfile", extensions], check=True)
    subprocess.run(["openssl", "verify", "-purpose", "sslserver", "-verify_ip", "127.0.0.1",
                    "-CAfile", ca, cert], check=True)
    version = subprocess.check_output(["plutil", "-extract", "CFBundleShortVersionString", "raw",
                                      str(app.parents[1] / "Info.plist")], text=True).strip()
    with subprocess.Popen([sys.executable, "-u", "tests/fake_portal.py", cert, key, root / "events",
                           meetings[0]["ts_start"], meetings[0]["ts_stop"], version],
                          stdout=subprocess.PIPE, text=True) as server:
        try:
            port = int(server.stdout.readline())
            subprocess.run([app, str(port), ca, out], check=True, timeout=90)
        finally:
            server.terminate()
