"""Generate local radio keys and hotspot credentials. No device writes or uploads."""
import argparse
import re
import secrets
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / 'firmware/libraries/PlantCommon/src/PlantSecretsLocal.h'

def mac(text):
    if not re.fullmatch(r'(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}', text):
        raise argparse.ArgumentTypeError('Use six hexadecimal bytes separated by colons')
    raw = bytes.fromhex(text.replace(':', ''))
    if raw[0] & 1 or raw == bytes(6):
        raise argparse.ArgumentTypeError('Use the board STA unicast MAC address')
    return raw

def initializer(value):
    return '{' + ','.join(f'0x{x:02x}' for x in value) + '}'

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--hub-mac', type=mac, required=True)
    p.add_argument('--node-mac', type=mac, required=True)
    p.add_argument('--replace', action='store_true', help='Rotate keys; reflash both boards afterwards')
    args = p.parse_args()
    if args.hub_mac == args.node_mac:
        p.error('Hub and node MAC addresses must differ')
    if DEST.exists() and not args.replace:
        p.error('Local credentials already exist; use --replace to rotate both boards')
    password = secrets.token_urlsafe(15)
    content = '#pragma once\nnamespace plant { namespace secrets {\n'
    content += 'constexpr bool PROVISIONED=true;\nconstexpr uint8_t CHANNEL=1, NODE_ID=1;\n'
    content += 'constexpr char AP_SSID[]="Plant-MVP";\n'
    content += f'constexpr char AP_PASSWORD[]="{password}";\n'
    for name, value in [('HUB_MAC', args.hub_mac), ('NODE_MAC', args.node_mac),
                        ('PMK', secrets.token_bytes(16)), ('LMK', secrets.token_bytes(16))]:
        content += f'constexpr uint8_t {name}[{len(value)}]={initializer(value)};\n'
    DEST.write_text(content + '} }\n', encoding='utf-8')
    # A formerly absent optional header is absent from GCC dependency files.
    # Touch its tracked parent so the first provision invalidates Arduino's cache.
    (DEST.parent / 'PlantSecrets.h').touch()
    print(f'Created {DEST}. Keep this file private. Flash both boards with the same file.')
    print('Hotspot password is recorded in AP_PASSWORD in that file.')

if __name__ == '__main__':
    main()
