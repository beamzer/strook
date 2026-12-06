#!/usr/bin/env python3
"""One-time Spotify login for Strook (Authorization Code with PKCE, so no client secret is involved).

Spotify only accepts http redirects to a loopback address, so the device cannot log in by itself: this script runs the
login on your computer and hands the resulting refresh token to the device (or prints it for the settings page).

    python3 tools/spotify_auth.py <client id>                      prints the refresh token
    python3 tools/spotify_auth.py <client id> --device kitchen.local   also stores it on the device

Your Spotify app (developer.spotify.com/dashboard) needs the redirect URI http://127.0.0.1:8888/callback.
The refresh token lasts 6 months; run this again when the device says LOG IN AGAIN.
Only the Python standard library is used.
"""

import argparse
import base64
import hashlib
import http.server
import json
import secrets
import sys
import threading
import urllib.parse
import urllib.request
import webbrowser

SCOPES = "user-read-currently-playing user-read-playback-state user-modify-playback-state"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("client_id", help="Client ID of your Spotify app")
    ap.add_argument("--device", help="Strook's address (e.g. strook-1a2b.local): store the token there")
    ap.add_argument("--port", type=int, default=8888, help="port of the redirect URI (default 8888)")
    args = ap.parse_args()

    redirect = f"http://127.0.0.1:{args.port}/callback"
    verifier = secrets.token_urlsafe(64)
    challenge = base64.urlsafe_b64encode(hashlib.sha256(verifier.encode()).digest()).rstrip(b"=").decode()
    state = secrets.token_urlsafe(16)
    result = {}

    class Callback(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            url = urllib.parse.urlparse(self.path)
            if url.path != "/callback":
                self.send_error(404)
                return
            q = urllib.parse.parse_qs(url.query)
            if q.get("state", [""])[0] != state:
                result["error"] = "state mismatch"
            elif "error" in q:
                result["error"] = q["error"][0]
            else:
                result["code"] = q.get("code", [""])[0]
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; charset=utf-8")
            self.end_headers()
            self.wfile.write(b"Done, you can close this tab and go back to the terminal.\n")
            threading.Thread(target=self.server.shutdown).start()

        def log_message(self, *a):
            pass

    server = http.server.HTTPServer(("127.0.0.1", args.port), Callback)
    auth = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
        "response_type": "code",
        "client_id": args.client_id,
        "scope": SCOPES,
        "redirect_uri": redirect,
        "code_challenge_method": "S256",
        "code_challenge": challenge,
        "state": state,
    })
    print("Log in to Spotify in the browser window that opens. If none opens, visit:\n" + auth + "\n")
    webbrowser.open(auth)
    server.serve_forever()

    if "code" not in result:
        sys.exit("Login failed: " + result.get("error", "no code"))

    body = urllib.parse.urlencode({
        "grant_type": "authorization_code",
        "code": result["code"],
        "redirect_uri": redirect,
        "client_id": args.client_id,
        "code_verifier": verifier,
    }).encode()
    req = urllib.request.Request("https://accounts.spotify.com/api/token", data=body,
                                 headers={"Content-Type": "application/x-www-form-urlencoded"})
    with urllib.request.urlopen(req, timeout=15) as r:
        token = json.load(r)["refresh_token"]

    if args.device:
        settings = f"spotify_client={args.client_id}\nspotify_token={token}\n".encode()
        req = urllib.request.Request(f"http://{args.device}/api/settings", data=settings,
                                     headers={"X-Strook": "1", "Content-Type": "text/plain"})
        try:
            with urllib.request.urlopen(req, timeout=15) as r:
                print(f"Stored on {args.device}: {r.read().decode().strip()}")
        except OSError as e:  # unknown name, device off, refused: the login itself worked, so keep the token
            print(f"Could not reach {args.device} ({e}).\n"
                  "Paste this refresh token on the device's settings page instead:\n" + token)
    else:
        print("Refresh token (paste it on the device's settings page):\n" + token)


if __name__ == "__main__":
    main()
