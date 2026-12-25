"""A small web server that hands requests to Git's own `git http-backend`."""

import base64, http.server, os, subprocess, threading


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def run(self):
        s = self.server
        path, _, query = self.path.partition("?")
        s.seen.append((self.command, self.path, dict(self.headers)))
        size = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(size)

        def reply(code, data=b"", kind="text/plain", **more):
            self.send_response(code)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(data)))
            [self.send_header(k.replace("_", "-"), v) for k, v in more.items()]
            self.end_headers()
            self.wfile.write(data)

        if s.hook:
            r = s.hook(self, path, query, body)
            if r is not None:
                return reply(*r[:-1], **r[-1]) if isinstance(r[-1], dict) else reply(*r)
        if (
            s.token
            and self.headers.get("Authorization")
            != "Basic " + base64.b64encode(b"x-access-token:" + s.token.encode()).decode()
        ):
            return reply(401, b"no", WWW_Authenticate='Basic realm="x"')
        env = {
            **os.environ,
            "GIT_PROJECT_ROOT": s.root,
            "GIT_HTTP_EXPORT_ALL": "1",
            "REQUEST_METHOD": self.command,
            "PATH_INFO": path,
            "QUERY_STRING": query,
            "CONTENT_TYPE": self.headers.get("Content-Type", ""),
            "CONTENT_LENGTH": str(size),
            "GIT_PROTOCOL": self.headers.get("Git-Protocol", ""),
            "HTTP_CONTENT_ENCODING": self.headers.get("Content-Encoding", ""),
            "REMOTE_USER": "x",
            "REMOTE_ADDR": "127.0.0.1",
        }
        out = subprocess.run(
            ["git", "http-backend"], input=body, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, env=env
        ).stdout
        head, _, data = out.partition(b"\r\n\r\n")
        h = dict(l.split(": ", 1) for l in head.decode().split("\r\n") if ": " in l)
        code = int(h.pop("Status", "200").split()[0])
        if s.tamper:
            data = s.tamper(path, data)
        reply(code, data, h.get("Content-Type", ""))

    do_GET = do_POST = run


def serve(root, token=None, tamper=None, hook=None):
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    s.handle_error = lambda *a: None
    s.root, s.token, s.tamper, s.hook, s.seen = root, token, tamper, hook, []
    threading.Thread(target=s.serve_forever, daemon=True).start()
    s.url = f"http://127.0.0.1:{s.server_port}"
    return s
