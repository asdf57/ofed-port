#!/usr/bin/env python3
"""Minimal QMP client: qmp.py SOCKET COMMAND [JSON-ARGS]. Prints the return value as JSON; exit 1 on error.
Log lines (command, reply, async events) go to stderr."""
import json, socket, sys, time

def main():
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr); return 2
    path, cmd = sys.argv[1], sys.argv[2]
    args = json.loads(sys.argv[3]) if len(sys.argv) > 3 else None
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(30)
    s.connect(path)
    f = s.makefile("rw")
    def recv():
        while True:
            line = f.readline()
            if not line:
                raise SystemExit("QMP: connection closed")
            msg = json.loads(line)
            if "event" in msg:
                print("event: " + json.dumps(msg), file=sys.stderr)
                continue
            return msg
    def send(execute, arguments=None):
        m = {"execute": execute}
        if arguments is not None:
            m["arguments"] = arguments
        f.write(json.dumps(m) + "\n"); f.flush()
        return recv()
    recv()  # greeting
    send("qmp_capabilities")
    r = send(cmd, args)
    stamp = time.strftime("%H:%M:%S")
    print("[%s] %s %s -> %s" % (stamp, cmd, json.dumps(args) if args is not None else "", json.dumps(r)), file=sys.stderr)
    if "error" in r:
        print(json.dumps(r["error"])); return 1
    print(json.dumps(r.get("return")))
    return 0

if __name__ == "__main__":
    sys.exit(main())
