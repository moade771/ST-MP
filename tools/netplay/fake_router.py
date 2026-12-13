#!/usr/bin/env python3
"""A pretend home router (UPnP port forwarding) for internet_test.ps1.

Its first port is "already taken" and it only knows permanent mappings, to
try the awkward answers real routers give. Prints what it was asked.
"""
import re
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PORT = int(sys.argv[1])
TAKEN = int(sys.argv[2])
PUBLIC_IP = sys.argv[3]
LOG = open(sys.argv[4], "w", buffering=1)
SERVICE = "urn:schemas-upnp-org:service:WANIPConnection:1"

DESCRIPTION = f"""<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device><serviceList>
<service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType><controlURL>/wrong</controlURL></service>
<service><serviceType>{SERVICE}</serviceType><controlURL>/ctl/IPConn</controlURL></service>
</serviceList></device></root>"""


class Router(BaseHTTPRequestHandler):
    def answer(self, status, body):
        data = body.encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def error(self, code):
        self.answer(500, f"<s:Envelope><s:Fault><errorCode>{code}</errorCode></s:Fault></s:Envelope>")

    def do_GET(self):
        self.answer(200, DESCRIPTION)

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        action = self.headers["SOAPAction"].strip('"').split("#")[-1]
        field = lambda name: (re.search(f"<{name}>(.*?)</{name}>", body) or [None, ""])[1]
        port, lease = field("NewExternalPort"), field("NewLeaseDuration")
        print(self.path, action, field("NewProtocol"), port, field("NewInternalPort"), lease, file=LOG)
        if self.path != "/ctl/IPConn":
            self.error(401)
        elif action == "GetExternalIPAddress":
            self.answer(200, f"<NewExternalIPAddress>{PUBLIC_IP}</NewExternalIPAddress>")
        elif action == "AddPortMapping" and int(port) == TAKEN:
            self.error(718)
        elif action == "AddPortMapping" and lease != "0":
            self.error(725)
        else:
            self.answer(200, "<ok/>")

    def log_message(self, *args):
        pass


HTTPServer(("127.0.0.1", PORT), Router).serve_forever()
