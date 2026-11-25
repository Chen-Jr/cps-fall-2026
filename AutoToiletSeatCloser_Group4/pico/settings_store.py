"""Keeps a few settings in a small JSON file on flash so they survive a reboot."""
import json


class SettingsStore:
    def __init__(self, path, defaults):
        self.path = path
        self.defaults = defaults

    def load(self):
        """The saved settings, with defaults for anything missing or unreadable."""
        data = dict(self.defaults)
        try:
            with open(self.path) as f:
                saved = json.load(f)
            if isinstance(saved, dict):
                data.update(saved)
        except (OSError, ValueError):
            pass        # no file yet, or a damaged one: use the defaults
        return data

    def save(self, data):
        """Write the settings. Returns False (without raising) on failure."""
        try:
            with open(self.path, "w") as f:
                json.dump(data, f)
            return True
        except OSError:
            return False
