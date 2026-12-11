#!/usr/bin/env python3
"""Nur OS ilovalar omborini HTTPS orqali ochadi (sinov uchun; QEMU ichidan https://repo.nur.test:8765)."""
import argparse
import functools
import http.server
import ssl


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default="out/repo")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--cert", required=True)
    ap.add_argument("--key", required=True)
    args = ap.parse_args()
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=args.dir)
    srv = http.server.ThreadingHTTPServer((args.bind, args.port), handler)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.load_cert_chain(args.cert, args.key)
    srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
    print(f">> https://{args.bind}:{args.port} -> {args.dir}", flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
