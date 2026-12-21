import re
import sys
from pathlib import Path

DOCS_BLOB = "https://gitlab.com/Hexadecinull/VineOS/VineOS-Documentation/-/blob/main/project/"
DOCS_ROOT = "https://gitlab.com/Hexadecinull/VineOS/VineOS-Documentation/-/blob/main/"

FILES = {
    "USER_AGREEMENT.md": "user_agreement.md",
    "PRIVACY.md": "privacy_policy.md",
}


def absolutize(text: str) -> str:
    text = re.sub(r"\]\(\.\./([^)]+)\)", lambda m: "](" + DOCS_ROOT + m.group(1) + ")", text)
    return re.sub(r"\]\((?!https?://|#)([^)]+)\)", lambda m: "](" + DOCS_BLOB + m.group(1) + ")", text)


def main() -> int:
    docs = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("../VineOS-Documentation/project")
    out = Path(__file__).resolve().parent.parent / "app/src/main/assets/legal"
    out.mkdir(parents=True, exist_ok=True)
    for source, target in FILES.items():
        src = docs / source
        if not src.is_file():
            print(f"missing {src}", file=sys.stderr)
            return 1
        (out / target).write_text(absolutize(src.read_text(encoding="utf-8")), encoding="utf-8")
        print(f"synced {source} -> {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
