"""Rewrite models/hardware_reference_hashes.json after a deliberate hardware change
(new board thickness, new power bank). verify.py compares against this file."""
import json,hashlib
import build as B
_,refs,_,_=B.build()
current={n:hashlib.sha256(b''.join(a.tobytes() for a in B.arrays(m))).hexdigest() for n,m in refs.items()}
(B.M/'hardware_reference_hashes.json').write_text(json.dumps(current,indent=2),encoding='utf8')
print(len(current))
