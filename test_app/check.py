"""Both services have to answer that they do not know the made-up key."""
import sys

said = {}
for line in open(sys.argv[1], encoding="utf-8", errors="replace"):
    part = line.strip().split("|")
    if part[0] == "RESULT":
        said[part[1]] = part[2:]
    if part[0] in ("RESULT", "MEMORY"):
        print(line.strip())
    if part[0] == "MEMORY":
        print("::notice::" + ", ".join(part[1:]))

wrong = 0
for name, words in {"meta": "access token", "arabybot": "key"}.items():
    outcome, status, error = said.get(name, ["", "", ""])
    if outcome != "the API refused the message" or status != "401" or words not in error:
        print(f"{name}: expected a refusal about the key")
        wrong += 1
print("failed" if wrong else "both services refused the made-up key")
sys.exit(1 if wrong else 0)
