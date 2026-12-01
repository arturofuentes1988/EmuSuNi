# JackSparrow - gestor de descargas para PS4. GPL-2.0-or-later (ver LICENSE).
#
# Datos para la prueba del PC: un archivo y una carpeta "de MEGA" cifrados como los cifra MEGA al subirlos (clave AES
# y vector al azar, la MAC por trozos, la clave del enlace = AES XOR (vector, MAC), los nombres en AES-CBC, las claves
# de la carpeta en AES-ECB). Con la biblioteca cryptography de Python: otra implementación que la de la app.
#   python3 -I make_fixtures.py <carpeta>
import base64
import json
import os
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes


def b64(raw):
    return base64.urlsafe_b64encode(raw).decode().rstrip("=")


def ecb_enc(key, data):
    e = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return e.update(data) + e.finalize()


def cbc_enc(key, iv, data):
    e = Cipher(algorithms.AES(key), modes.CBC(iv)).encryptor()
    return e.update(data) + e.finalize()


def ctr(key, nonce, data):
    e = Cipher(algorithms.AES(key), modes.CTR(nonce + bytes(8))).encryptor()
    return e.update(data) + e.finalize()


def chunks(size):
    # Como mega.py: 128 KB, 256 KB... 1 MB, y luego 1 MB cada uno.
    p, s = 0, 0x20000
    while p + s < size:
        yield p, s
        p += s
        if s < 0x100000:
            s += 0x20000
    yield p, size - p


def mega_mac(key, nonce, plain):
    acc = bytes(16)
    for start, size in chunks(len(plain)):
        chunk = plain[start:start + size]
        if len(chunk) % 16 or not chunk:
            chunk += bytes(16 - len(chunk) % 16)
        mac = cbc_enc(key, nonce + nonce, chunk)[-16:]
        acc = ecb_enc(key, bytes(a ^ b for a, b in zip(acc, mac)))
    return bytes(acc[i] ^ acc[i + 4] for i in range(4)) + bytes(acc[8 + i] ^ acc[12 + i] for i in range(4))


def attrs(key16, name):
    text = b"MEGA" + json.dumps({"n": name}, ensure_ascii=False).encode()
    text += bytes(16 - len(text) % 16) if len(text) % 16 else b""
    return b64(cbc_enc(key16, bytes(16), text))


def mega_file(size):
    aes = os.urandom(16)
    nonce = os.urandom(8)
    plain = os.urandom(size)
    meta = mega_mac(aes, nonce, plain)
    tail = nonce + meta
    k32 = bytes(a ^ b for a, b in zip(aes, tail)) + tail
    return k32, aes, plain, ctr(aes, nonce, plain)


def main(out):
    os.makedirs(out, exist_ok=True)
    fixtures = {}
    # Un archivo público (3,3 MB: muchos trozos, el último a medias).
    k32, aes, plain, cipher = mega_file(3_333_333)
    open(out + "/file.plain", "wb").write(plain)
    open(out + "/file.cipher", "wb").write(cipher)
    fixtures["file"] = {"handle": "FiLeHnD1", "key": b64(k32), "size": len(plain),
                        "at": attrs(aes, "Chrono Trigger (USA) [T+Spa].sfc")}
    # Uno vacío y uno de 16 bytes justos (los bordes de la MAC).
    for name, size in (("empty", 0), ("tiny", 16), ("odd", 1000)):
        k, a, p, c = mega_file(size)
        open(out + f"/{name}.plain", "wb").write(p)
        open(out + f"/{name}.cipher", "wb").write(c)
        fixtures[name] = {"key": b64(k), "size": size}
    # Una carpeta: raíz -> 2 archivos y la subcarpeta "A" -> 1 archivo.
    folder_key = os.urandom(16)
    root_key = os.urandom(16)
    sub_key = os.urandom(16)
    nodes = [
        {"h": "RooTHnd1", "p": "OwNeR123", "t": 1, "a": attrs(root_key, "Romset Prueba"),
         "k": "RooTHnd1:" + b64(ecb_enc(folder_key, root_key)), "ts": 1},
        {"h": "SuBHnd01", "p": "RooTHnd1", "t": 1, "a": attrs(sub_key, "A"),
         "k": "RooTHnd1:" + b64(ecb_enc(folder_key, sub_key)), "ts": 1},
    ]
    files = []
    for idx, (name, parent, size) in enumerate([("Super Mario World (Europe) (Es).smc", "RooTHnd1", 524_288),
                                                 ("Terranova (Japan) [T+Spa].sfc", "RooTHnd1", 300_001),
                                                 ("Secret of Mana (Europe) [T-Spa1.0].sfc", "SuBHnd01", 2_100_000)]):
        k, a, p, c = mega_file(size)
        handle = "FoLdF%03d" % idx
        open(out + f"/{handle}.plain", "wb").write(p)
        open(out + f"/{handle}.cipher", "wb").write(c)
        # Como en una carpeta real: el archivo puede traer claves de otras carpetas de su dueño antes de la buena
        # (cifradas con otras claves), y la buena va con la carpeta compartida, no con el código del enlace.
        wrong = "".join("OtRo%04d:%s/" % (w, b64(os.urandom(32))) for w in range(idx))
        nodes.append({"h": handle, "p": parent, "t": 0, "s": size, "a": attrs(a, name),
                      "k": wrong + "RooTHnd1:" + b64(ecb_enc(folder_key, k)), "ts": 1})
        files.append({"handle": handle, "name": name, "size": size})
    fixtures["folder"] = {"handle": "PuBLiC01", "key": b64(folder_key), "answer": [{"f": nodes, "ok": [], "s": []}],
                          "files": files}
    json.dump(fixtures, open(out + "/fixtures.json", "w"), indent=1)
    print("datos de prueba en", out)


if __name__ == "__main__":
    main(sys.argv[1])
