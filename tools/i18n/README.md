# Translations

The German text in the Kotlin code is the key: `tr("Empfang starten")`, with arguments
`tr("Kanal {0} · {1} Sender gefunden", ch, n)`. Texts kept in lists or enums are marked with
`N("…")` and translated where they are shown (getter calling `tr`). Equal German words with
different meanings get a context: `tr("Nachrichten||PTY")`.

A text with a count comes as a pair, because the other languages inflect more than the noun:
`trCount(n, N("{0} Zeile"), N("{0} Zeilen"), n)` takes the first text for one thing (in French and
Portuguese also for none) and the second otherwise. Where the German is the same in both, the
singular gets the context `||Einzahl`. A bare counted noun is `countOf(n, tr("Kanal"), tr("Kanäle"))`.

After adding or changing texts:

1. `python3 -I tools/i18n/number.py app/src/main/java/app/pocketspectra <first new number>`
   appends new texts to `keys-order.json` (numbers never change) and lists them.
2. Add a block per new number to a file in `tr/` (`#123`, then `en …`, `es …`, `fr …`, `pt …`,
   `zh …`; `#123 =` for names that are the same in every language).
3. `python3 -I tools/i18n/merge.py app/src/main/java/app/pocketspectra app/src/main/assets/i18n.txt`
   checks completeness and placeholders and writes the file the app reads.

The JUnit test `I18nTest` fails when a text in the code is missing from `i18n.txt`.

`rewrite.py` did the first marking of all texts (1.8.0); `missed.py` lists literals that still
look German.
