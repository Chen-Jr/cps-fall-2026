"""Enter internet/MQTT credentials locally without putting passwords in chat."""
import json
from pathlib import Path
import tkinter as tk
from tkinter import messagebox

ROOT = Path(__file__).resolve().parents[1]
DEST = ROOT / 'firmware/hub/PlantCloudLocal.h'
BROKER = 'bb02f0a4.ala.us-east-1.emqxsl.com'

def save_credentials(fields):
    values = {key: field.get() for key, field in fields.items()}
    required = ['WIFI_SSID', 'MQTT_USERNAME', 'MQTT_PASSWORD']
    if any(not values[key] for key in required):
        raise ValueError('Enter the Wi-Fi name, MQTT username and MQTT password.')
    if len(values['WIFI_SSID'].encode()) > 32:
        raise ValueError('Wi-Fi name must be at most 32 bytes.')
    if len(values['WIFI_PASSWORD'].encode()) > 63:
        raise ValueError('Wi-Fi password must be at most 63 bytes.')
    if any(any(ord(ch) < 32 for ch in value) for value in values.values()):
        raise ValueError('Values must not contain control characters.')
    # JSON escaping produces valid UTF-8 C++ string literals for these fields.
    lines = ['#pragma once', '#include <stdint.h>',
             'namespace plant { namespace cloudconfig {',
             'constexpr bool ENABLED = true;']
    for key, value in values.items():
        lines.append(f'constexpr char {key}[] = {json.dumps(value, ensure_ascii=False)};')
    lines.extend([f'constexpr char MQTT_HOST[] = "{BROKER}";',
                  'constexpr uint16_t MQTT_PORT = 8883;',
                  'constexpr char TOPIC_PREFIX[] = "plants/desk1";', '} }'])
    DEST.write_text('\n'.join(lines)+'\n', encoding='utf-8')
    # Invalidate Arduino's optional-header dependency on first configuration.
    (DEST.parent / 'PlantCloudConfig.h').touch()

def main():
    window = tk.Tk()
    window.title('Plant Hub — Cloud Connection')
    window.resizable(False, False)
    tk.Label(window, text='Enter credentials on this computer. Passwords are not sent to chat.',
             padx=20, pady=14).grid(row=0, column=0, columnspan=2)
    fields = {}
    definitions = [('WIFI_SSID', 'Home 2.4 GHz Wi-Fi name', False, ''),
                   ('WIFI_PASSWORD', 'Wi-Fi password', True, ''),
                   ('MQTT_USERNAME', 'EMQX MQTT username', False, 'plant_hub'),
                   ('MQTT_PASSWORD', 'EMQX MQTT password', True, '')]
    for row, (key, label, hidden, default) in enumerate(definitions, 1):
        tk.Label(window, text=label, padx=15, pady=8).grid(row=row, column=0, sticky='w')
        field = tk.Entry(window, width=38, show='*' if hidden else '')
        field.insert(0, default)
        field.grid(row=row, column=1, padx=15, pady=8)
        fields[key] = field
    def save():
        try:
            if DEST.exists() and not messagebox.askyesno('Replace cloud settings',
                    'Replace the cloud credentials stored on this computer?'):
                return
            save_credentials(fields)
        except (ValueError, OSError) as error:
            messagebox.showerror('Cloud settings', str(error))
            return
        messagebox.showinfo('Saved', 'Cloud settings saved. Upload the updated Hub and Node firmware.')
        window.destroy()
    tk.Button(window, text='Save locally', command=save, padx=20).grid(
        row=5, column=0, columnspan=2, pady=18)
    window.mainloop()

if __name__ == '__main__':
    main()
