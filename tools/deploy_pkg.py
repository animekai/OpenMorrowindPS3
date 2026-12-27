#!/usr/bin/env python3
"""
Sube un PKG a la PS3 por FTP, lo instala con webMAN MOD, verifica que el
TITLE_ID quedo instalado y borra el PKG de la consola.

Uso:
    python3 tools/deploy_pkg.py <pkg.ruta> <pkg.nombre> <MMDD-HHMM> <TITLE_ID>

La IP de la consola se toma de:
    1. la variable de entorno PS3_HOST
    2. si no, se pide por argumento opcional --host
Nunca esta quemada en el repositorio.
"""

import argparse
import ftplib
import os
import sys
import time
import urllib.request

DEFAULT_PORT = 21


def parse_args():
    p = argparse.ArgumentParser(description="Deploy de PKG a PS3 via FTP + webMAN MOD")
    p.add_argument("pkg_path", help="Ruta local del .pkg")
    p.add_argument("pkg_name", help="Nombre del .pkg en la consola")
    p.add_argument("stamp", help="Sello MMDD-HHMM del build")
    p.add_argument("title_id", help="TITLE_ID / APPID (ej. MORR0004)")
    p.add_argument("--host", default=os.environ.get("PS3_HOST"),
                   help="IP de la consola (o variable de entorno PS3_HOST)")
    p.add_argument("--port", type=int, default=DEFAULT_PORT)
    p.add_argument("--wait", type=int, default=12,
                   help="Segundos de espera tras disparar la instalacion")
    return p.parse_args()


def ftp_connect(host, port):
    f = ftplib.FTP()
    f.connect(host, port, timeout=15)
    f.login("anonymous", "anonymous@")
    f.set_pasv(True)
    return f


def main():
    args = parse_args()

    if not args.host:
        sys.exit("Falta la IP de la consola: usa --host o export PS3_HOST=...")
    if not os.path.isfile(args.pkg_path):
        sys.exit(f"No existe el PKG: {args.pkg_path}")

    host = args.host
    print(f"PKG      : {args.pkg_name}")
    print(f"Stamp    : {args.stamp}")
    print(f"TITLE_ID : {args.title_id}")
    print(f"Consola  : {host}:{args.port}")

    # 1/5 subir
    f = ftp_connect(host, args.port)
    with open(args.pkg_path, "rb") as inp:
        f.storbinary(f"STOR /dev_hdd0/packages/{args.pkg_name}", inp)
    size = f.size(f"/dev_hdd0/packages/{args.pkg_name}")
    print(f"[1/5] OK: subido (size remoto={size})")
    f.quit()

    # 2/5 disparar instalacion webMAN
    url = f"http://{host}/install.ps3/dev_hdd0/packages/{args.pkg_name}"
    with urllib.request.urlopen(url, timeout=60) as resp:
        body = resp.read(300).decode("utf-8", "replace")
        print(f"[2/5] webMAN respondio: HTTP {resp.status}")
        print("      " + body.replace("\n", " ")[:160])

    # 3/5 espera
    print(f"[3/5] Esperando {args.wait}s para que termine la instalacion...")
    time.sleep(args.wait)

    # 4/5 verificar
    f = ftp_connect(host, args.port)
    try:
        games = [x for x in f.nlst("/dev_hdd0/game") if args.title_id in x.upper()]
    except ftplib.error_perm:
        games = []
    if not games:
        f.quit()
        sys.exit(f"[4/5] FAIL: {args.title_id} NO aparece instalado. "
                 f"El PKG se queda en /dev_hdd0/packages/")
    print(f"[4/5] OK: instalado -> {games[0]}")

    # 5/5 limpiar
    f.delete(f"/dev_hdd0/packages/{args.pkg_name}")
    print("[5/5] OK: PKG borrado de la consola")
    f.quit()
    print(f"=== Despliegue completado: {args.pkg_name} ===")


if __name__ == "__main__":
    main()