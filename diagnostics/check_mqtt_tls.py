import json
import socket
import ssl

HOST = "sensors.good-soft.com"
PORT = 8883

context = ssl.create_default_context()
with socket.create_connection((HOST, PORT), timeout=15) as raw_socket:
    with context.wrap_socket(raw_socket, server_hostname=HOST) as tls_socket:
        certificate = tls_socket.getpeercert()
        result = {
            "host": HOST,
            "port": PORT,
            "tls_version": tls_socket.version(),
            "cipher": tls_socket.cipher(),
            "subject": certificate.get("subject"),
            "issuer": certificate.get("issuer"),
            "subjectAltName": certificate.get("subjectAltName"),
            "notBefore": certificate.get("notBefore"),
            "notAfter": certificate.get("notAfter"),
            "verification": "system CA verification and hostname check passed",
        }
        print(json.dumps(result, ensure_ascii=False, indent=2))
