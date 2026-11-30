#!/usr/bin/env python3
# Independent check of tests/vectors/enrol_vectors.h with Python's
# cryptography library (no FAS PHP code): python3 tests/vectors/check_vectors.py
import hashlib, hmac, re, sys, os
from cryptography.hazmat.primitives.asymmetric.x25519 import X25519PrivateKey, X25519PublicKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF
from cryptography.hazmat.primitives import hashes

src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'enrol_vectors.h')).read()
def table(name):
    struct = re.search(r'struct enrol_%s_vector \{(.*?)\};' % name, src).group(1)
    cols = re.findall(r'(\w+);', struct)
    body = re.search(r'%s_vectors\[\] = \{\n(.*?)\n\};' % name, src, re.S).group(1)
    rows = []
    for line in body.split('\n'):
        vals = re.findall(r'"((?:[^"\\]|\\.)*)"|\b(\d+)\b(?=[,}])', line.strip()[1:-2])
        vals = [a.encode().decode('unicode_escape') if a or not b else int(b) for a, b in vals]
        if len(vals) == len(cols):
            rows.append(dict(zip(cols, vals)))
    return rows

def hkdf(ikm, salt, info):
    return HKDF(hashes.SHA256(), 32, salt, info).derive(ikm)
H = lambda k, m: hmac.new(k.encode(), m.encode(), hashlib.sha256).hexdigest()
n = 0
def ok(c, what):
    global n
    if not c: sys.exit('FAIL ' + what)
    n += 1

for r in table('routerkey'):
    ikm = hashlib.pbkdf2_hmac('sha256', r['master'].encode(), b'opennds/12 faskey pbkdf2', 50000, 32)
    ok(ikm.hex() == r['ikm'], 'ikm')
    ok(hkdf(ikm, b'opennds/12 faskey salt', ('opennds/12 fas %s:%d' % (r['gatewayhash'], r['generation'])).encode()).hex() == r['key'], 'router key')
for r in table('wrap'):
    gh, rid = r['gatewayhash'], r['request_id']
    ok(hashlib.sha256(r['gatewayname'].encode()).hexdigest() == gh, 'gatewayhash')
    sk = X25519PrivateKey.from_private_bytes(bytes.fromhex(r['router_sk']))
    ok(sk.public_key().public_bytes_raw().hex() == r['router_pk'], 'router pk')
    ok(X25519PrivateKey.from_private_bytes(bytes.fromhex(r['eph_sk'])).public_key().public_bytes_raw().hex() == r['eph_pk'], 'eph pk')
    _, eph, iv, ct, tag = r['reply'].split(' ')
    ok(_ == 'approved' and eph == r['eph_pk'] and iv == r['iv'] and ct == r['ciphertext'] and tag == r['tag'], 'reply')
    shared = sk.exchange(X25519PublicKey.from_public_bytes(bytes.fromhex(eph)))
    ok(shared.hex() == r['shared'], 'shared')
    wk = hkdf(shared, b'opennds/12 enrol salt', '\n'.join(['opennds/12 enrol wrap', gh, rid, eph, r['router_pk']]).encode())
    ok(wk.hex() == r['wrap_key'], 'wrap key')
    pt = AESGCM(wk).decrypt(bytes.fromhex(iv), bytes.fromhex(ct + tag), ('opennds/12 enrol\n%s\n%s' % (gh, rid)).encode())
    ok(pt.decode() == r['router_key'], 'unwrap')
for r in table('pairing'):
    d = hashlib.sha256('\n'.join(['opennds/12 pairing', r['gatewayhash'], r['request_id'], r['pubkey'], r['fas_nonce']]).encode()).digest()
    c = '%08d' % (int.from_bytes(d[:4], 'big') % 100000000)
    ok(c == r['digits'] and c[:4] + ' ' + c[4:] == r['code'], 'pairing code')
for r in table('authmac'):
    ok(H(r['key'], '%s\n%s\n%s' % (r['action'], r['gatewayhash'], r['payload'])) == r['mac'], 'authmac')
for r in table('status'):
    ok(H(r['key'], '%s\n%s\n%s' % (r['word'], r['gatewayhash'], r['nonce'])) == r['sig'], 'status sig')
for r in table('disabled'):
    ok(H(r['key'], 'disabled\n' + r['gatewayhash']) == r['sig'], 'disabled sig')
ok(n > 60, 'enough vectors')
print('%d vector checks passed' % n)
