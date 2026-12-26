"""The type this Linux machine gives each of 60 common extensions, from the sources a desktop browser asks.

Order: the shared-mime-info guess from the name, kept when some installed application handles it, else the first
line of /etc/mime.types that lists the extension.
"""
import platform
import sys

from gi.repository import Gio

EXTENSIONS = (
    "pdf doc docx xls xlsx ppt pptx odt ods odp rtf txt csv md epub "
    "jpg jpeg png gif webp bmp tiff svg heic heif avif ico psd eps "
    "zip rar 7z tar gz bz2 xz tgz iso "
    "html htm css js json xml yaml yml py java c cpp h cs php rb go rs sh ts sql log"
).split()


def mime_types(path="/etc/mime.types"):
    found = {}
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            fields = line.split("#", 1)[0].split()
            for extension in fields[1:]:
                found.setdefault(extension.lower(), fields[0])
    return found


def guess(extension):
    content_type, _ = Gio.content_type_guess("file." + extension, None)
    return Gio.content_type_get_mime_type(content_type) or ""


def has_application(mime):
    content_type = Gio.content_type_from_mime_type(mime)
    if not content_type or Gio.content_type_is_unknown(content_type):
        return False
    return Gio.AppInfo.get_default_for_type(content_type, False) is not None


def main(out):
    listed = mime_types()
    rows = ["# system=" + platform.platform(), "# columns=extension, guess, guess has an application, mime.types, answer"]
    for extension in EXTENSIONS:
        guessed = guess(extension)
        handled = bool(guessed) and guessed != "application/octet-stream" and has_application(guessed)
        fallback = listed.get(extension, "")
        answer = guessed if handled else fallback
        rows.append("\t".join((extension, guessed, str(int(handled)), fallback, answer)))
    with open(out, "w", encoding="utf-8", newline="\n") as handle:
        handle.write("\n".join(rows) + "\n")
    print("\n".join(rows))


if __name__ == "__main__":
    main(sys.argv[1])
