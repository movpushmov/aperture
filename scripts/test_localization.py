"""Check the UI catalog without opening a desktop or changing the OS language."""
from pathlib import Path
import re
from unittest import TestCase

src = Path(__file__).resolve().parents[1] / 'src'
catalog = src / 'locales/en.te'
literal = r'"((?:[^"\n\\]|\\.)*)"'
tokens = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|' + literal)
entries = re.compile(r'messages\.set\(' + literal + r',\s*' + literal + r'\);')


class TranslationTests(TestCase):
    def test_english_catalog(self):
        text = catalog.read_text(encoding='utf-8')
        pairs = entries.findall(text)
        self.assertEqual(len(pairs), text.count('messages.set('))
        self.assertEqual(len(dict(pairs)), len(pairs), 'Duplicate translation key')
        for key, translation in pairs:
            self.assertTrue(translation.strip(), key)
            self.assertNotRegex(translation, '[А-Яа-яЁё]', key)
            # Some labels surround a runtime value, such as a file name.
            self.assertEqual(key.startswith(' '), translation.startswith(' '), key)
            self.assertEqual(key.endswith(' '), translation.endswith(' '), key)

    def test_source_labels_are_covered(self):
        keys = dict(entries.findall(catalog.read_text(encoding='utf-8')))
        missing = []
        for path in sorted(src.rglob('*.te')):
            if path == catalog or '.teyra' in path.parts:
                continue
            for match in tokens.finditer(path.read_text(encoding='utf-8')):
                name = match[1]
                # Language names always appear in their own language.
                if not name or name == 'Русский' or not re.search('[А-Яа-яЁё]', name):
                    continue
                if name not in keys:
                    missing.append((str(path.relative_to(src)), name))
        self.assertEqual(missing, [])
