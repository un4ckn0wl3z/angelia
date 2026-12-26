# Angelia

**English** · [ไทย](README.th.md)

Translates speech and on-screen subtitles in real time, and video files and books offline, with the LLM of your choice: Ollama on your PC, Ollama Cloud, or any OpenAI-compatible API.

*Named after Angelia, Greek goddess of messages and daughter of Hermes.*

![The translation under a video's Chinese subtitle](docs/en/overlay.png)

Works with any program: a browser, the Bilibili app, VLC, a game.

| What you have | Tab | How it works |
|---|---|---|
| A video without subtitles | Live → Listen | Hears what the PC is playing → speech to text → translation |
| Subtitles you can turn on, burned-in subtitles, a game | Live → Read subtitles on screen | You drag a box around the subtitles → OCR → translation |
| A video file or a link | Files / links | From its subtitles if it has any, or else from the sound → a `.srt` file |
| A PDF or scanned pages | Books | The page and its translation side by side |

![The Live tab](docs/en/live.png)

*The pictures show the real program. The video, the book page and the translations in them are samples made for this page.*

## Languages

**From:** Chinese, Cantonese, English, Japanese, Korean, Thai, Vietnamese, Indonesian, Malay, Hindi, Arabic, Russian, Ukrainian, French, German, Spanish, Portuguese, Italian, Dutch, Polish, Turkish, or detected automatically
**To:** all of these except Cantonese, plus Traditional Chinese

- The program itself speaks English and Thai: choose in the top right corner (the window opens again).
- Chinese, Cantonese, English, Japanese and Korean speech is read by SenseVoice (fast). Other languages and "Detect automatically" use Whisper small (slower), so choose the language if you know it.
- "Detect automatically" reads only Chinese, Japanese and Latin letters on screen, and always uses the sound for links.

## Install

Windows 10 (2004) or later, 64-bit: get `Angelia-…-windows-x64.zip` from [Releases](https://github.com/un4ckn0wl3z/angelia/releases), unpack it and open `Angelia.exe`. It isn't code-signed: if SmartScreen warns you, press More info → Run anyway.

Set up a translator in the **Translator** tab, then press **Test**.

- **Ollama on this PC**: install [Ollama](https://ollama.com/download) and run `ollama pull gemma4:e4b`. It's only fast if the whole model fits in VRAM (try `gemma4:e2b` on a small graphics card).
  - Models made only for translating work too: `ollama pull translategemma` or `ollama pull hf.co/tencent/Hy-MT2-7B-GGUF:Q4_K_M` (small graphics card: `hf.co/tencent/Hy-MT2-1.8B-GGUF:Q4_K_M`). Angelia knows them by name and asks them the way they were trained, with your topic, glossary and the lines before. "Explain page" is better with a general model such as gemma4.
- **Ollama Cloud**: make an API key at ollama.com.
- **OpenAI-compatible APIs** (OpenAI, Gemini, LM Studio …) or **DeepL**.

The speech and text reading models are downloaded the first time they're needed (SenseVoice 240 MB, Whisper 375 MB, reading 18–31 MB).

## Hotkeys

| Keys | |
|---|---|
| Ctrl+Alt+S | Start / stop |
| Ctrl+Alt+T | Show / hide the translation |
| Ctrl+Alt+R | Translate this line again |
| Ctrl+Alt+A | Choose the subtitle area |

Hermes uses the same keys: if both are open, the second one doesn't get them.

## Books (PDF and pictures)

Open a PDF or pictures of pages in the **Books** tab, or drop them on the window. Click a paragraph on either side to find it on the other.

![A Chinese page set in columns, with its translation](docs/en/book.png)

- Reads PDFs with text, scans, photos that lean a little, pages in columns, and Chinese and Japanese running down the page.
- The open page is translated first, then the next one. A book opens again where you left it.
- **Explain page**: the AI sums it up and explains its hard words, names and sayings (not with DeepL).
- **Only a part**: drag over any piece of the page. It is read from the picture (OCR), enlarged first, and translated at the top with the text that was read under it. Good for captions, notes, tables, small print, or a paragraph the page's own reading got wrong.
- **Whole book** saves the translation as an HTML file.
- Book scanners such as CZUR: scan to PDF or JPG with the scanner's own program, then open that here.

Handwriting, strongly curved pages and the small double-line notes in old books may be misread.

## Glossary

The **Glossary** tab says how words must be translated, in one set for each book or course.

![The Glossary tab](docs/en/glossary.png)

- Books choose theirs in the **Books** tab, and each book remembers it. Live and files use the one chosen in the **Translator** tab.
- When you add or change a word, kept translations that don't follow it are made again, except the ones you corrected yourself.
- **Save to file** / **Open from file**: a text file with one word a line, such as `道 = Tao`. CSV lists can be opened too.
- Doesn't work with DeepL.

## Library

Every translated line is kept on your PC, by language pair. The same sentence then shows at once without asking the translator, live, in files and in books.

- Correct a translation in the **History** or **Library** tab (double-click). The translator never overwrites your words.
- Live, a sentence read up to about 1 letter in 10 differently still uses the kept translation, unless the difference is a number, a chord, a negation or a direction.
- Changing the model or the topic doesn't change what's kept. For a new translation press Ctrl+Alt+R, or delete the line.
- It can be exported and imported, and reads Hermes packs (English → Thai).

## Slow?

**Time** in the Live tab shows where it goes: *speech / reading* happens on your PC, *first words* and *done* are the translator. If an Ollama model spills from the graphics card to the CPU, Angelia tells you: choose a smaller one or use Ollama Cloud.

When listening, it translates while people are still talking and corrects itself at the end of the sentence, which asks the translator more often. If yours costs money or has a quota, turn off "Translate while they're still talking". Reading subtitles is still faster and more accurate: use it whenever the video has them.

## Tips

- **Topic / terms** makes translations better, for example `acoustic guitar course; 击勾弦 = hammer-on/pull-off`.
- For a long video you'll watch again, Files / links beats Live: the timing is right and the translator sees more context.
- Bilibili gives its AI subtitles only to signed-in users: choose the browser you're signed in with (Chrome and Edge cookies often can't be read on Windows, so use Firefox), or choose a `cookies.txt` file in the Netscape format, exported from any browser with an extension. Angelia only reads that file. Whoever has it is signed in as you: don't share it. Without them the sound is used.

## Limits

- Vietnamese read from the screen still has some spelling mistakes.
- Loud music over speech causes mistakes.
- With a translator on your PC, everything stays on it. With a cloud one only text is sent, never sound or pictures.
- API keys are kept as plain text in `%APPDATA%\un4ckn0wl3z\Angelia\angelia.ini`.

## Development

C++20, Qt 6.4 or later, CMake. Built on the structure of [Hermes](https://github.com/un4ckn0wl3z/hermes) (screen capture, subtitle box, streaming translators).

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build && ./build/angelia_tests
```

Texts in the program are written in both languages side by side: `ui("ไทย", "English")`.

To release: Actions → build → Run workflow → tick release (or push a tag `v…` that matches the version in CMakeLists.txt).

Uses [sherpa-onnx](https://github.com/k2-fsa/sherpa-onnx), [SenseVoice](https://github.com/FunAudioLLM/SenseVoice), [Whisper](https://github.com/openai/whisper), [PP-OCR](https://github.com/PaddlePaddle/PaddleOCR), [PDFium](https://pdfium.googlesource.com/pdfium/) ([prebuilt](https://github.com/bblanchon/pdfium-binaries)), [FFmpeg](https://ffmpeg.org) and [yt-dlp](https://github.com/yt-dlp/yt-dlp) (the last two are downloaded when you use Files / links).
