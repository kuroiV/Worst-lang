#!/usr/bin/env python3
"""WORST Language Server Protocol (LSP) server over stdio JSON-RPC 2.0.

Supported methods (verified):
  - initialize / initialized / shutdown / exit
  - textDocument/didOpen / textDocument/didChange -> real publishDiagnostics via `worst check`
  - textDocument/completion -> WORST keywords, primitive types, and std/ module names
  - textDocument/documentSymbol -> structs, enums, functions in open document
  - textDocument/hover -> signature preview for symbols defined in open document or std/
  - textDocument/definition -> open documents and std/*.wr declaration jump
  - textDocument/references -> identifier occurrences across all open documents
  - textDocument/rename -> WorkspaceEdit replacing identifier occurrences across all open documents

Not yet implemented: type-aware scope disambiguation, semantic tokens, signature help, code actions.
"""
import json
import os
import re
import subprocess
import sys
import tempfile

KEYWORDS = [
    "module", "import", "struct", "own", "enum", "fn", "pub", "impl",
    "let", "mut", "const", "if", "else", "while", "for", "in", "match",
    "return", "break", "continue", "unsafe", "as", "true", "false",
]
TYPES = ["i64", "i32", "u8", "usize", "f64", "bool", "void", "str"]

DIAG_RE = re.compile(r"^[^:]+:(\d+):(\d+):\s*(error|warning):\s*(.+)$")
DECL_RE = re.compile(r"^\s*(?:pub\s+)?(?:own\s+)?(fn|struct|enum)\s+([A-Za-z_][A-Za-z0-9_]*)")
IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def find_worst_bin():
    here = os.path.dirname(os.path.abspath(__file__))
    cand = os.path.abspath(os.path.join(here, "..", "worst"))
    if os.path.isfile(cand) and os.access(cand, os.X_OK):
        return cand
    return "worst"


def read_msg():
    headers = {}
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            return None
        text = line.decode("ascii", errors="replace").strip()
        if not text:
            break
        if ":" in text:
            k, v = text.split(":", 1)
            headers[k.strip().lower()] = v.strip()
    length = int(headers.get("content-length", "0"))
    if length <= 0:
        return None
    body = sys.stdin.buffer.read(length)
    if not body:
        return None
    return json.loads(body.decode("utf-8"))


def send_msg(obj):
    data = json.dumps(obj).encode("utf-8")
    sys.stdout.buffer.write(f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data)
    sys.stdout.buffer.flush()


def index_symbols(text, uri=""):
    syms = []
    for idx, line in enumerate(text.splitlines()):
        m = DECL_RE.match(line)
        if m:
            kind_str, name = m.group(1), m.group(2)
            kind = 12 if kind_str == "fn" else (23 if kind_str == "struct" else 10)
            col = line.find(name)
            syms.append({
                "name": name,
                "kind": kind,
                "uri": uri,
                "line": idx,
                "col": max(0, col),
                "signature": line.strip().rstrip("{").strip(),
            })
    return syms


def load_std_symbols(std_dir):
    out = []
    if not os.path.isdir(std_dir):
        return out
    for fn in sorted(os.listdir(std_dir)):
        if not fn.endswith(".wr"):
            continue
        full = os.path.join(std_dir, fn)
        uri = "file://" + full
        try:
            with open(full, "r", encoding="utf-8") as f:
                out.extend(index_symbols(f.read(), uri))
        except OSError:
            pass
    return out


def word_at(text, line_idx, char_idx):
    lines = text.splitlines()
    if line_idx < 0 or line_idx >= len(lines):
        return None
    line = lines[line_idx]
    for m in IDENT_RE.finditer(line):
        if m.start() <= char_idx <= m.end():
            return m.group(0)
    return None


def find_occurrences(text, name):
    ranges = []
    for idx, line in enumerate(text.splitlines()):
        for m in IDENT_RE.finditer(line):
            if m.group(0) == name:
                ranges.append({
                    "start": {"line": idx, "character": m.start()},
                    "end": {"line": idx, "character": m.end()},
                })
    return ranges


def run_diagnostics(worst_bin, uri, text):
    diags = []
    with tempfile.NamedTemporaryFile("w", suffix=".wr", delete=False, encoding="utf-8") as tf:
        tf.write(text)
        tpath = tf.name
    try:
        res = subprocess.run([worst_bin, "check", tpath], capture_output=True, text=True, timeout=10)
        for line in (res.stderr or "").splitlines():
            m = DIAG_RE.match(line.strip())
            if m:
                ln = max(0, int(m.group(1)) - 1)
                col = max(0, int(m.group(2)) - 1)
                sev = 1 if m.group(3) == "error" else 2
                diags.append({
                    "range": {"start": {"line": ln, "character": col}, "end": {"line": ln, "character": col + 1}},
                    "severity": sev,
                    "source": "worst",
                    "message": m.group(4),
                })
    finally:
        if os.path.exists(tpath):
            os.unlink(tpath)
    send_msg({
        "jsonrpc": "2.0",
        "method": "textDocument/publishDiagnostics",
        "params": {"uri": uri, "diagnostics": diags},
    })


def main():
    worst_bin = find_worst_bin()
    std_dir = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "std"))
    std_mods = sorted(f[:-3] for f in os.listdir(std_dir) if f.endswith(".wr")) if os.path.isdir(std_dir) else []
    std_syms = load_std_symbols(std_dir)

    docs = {}
    shutdown_seen = False
    while True:
        msg = read_msg()
        if msg is None:
            break
        method = msg.get("method")
        mid = msg.get("id")
        params = msg.get("params") or {}

        if method == "initialize":
            send_msg({
                "jsonrpc": "2.0",
                "id": mid,
                "result": {
                    "capabilities": {
                        "textDocumentSync": 1,
                        "completionProvider": {"resolveProvider": False},
                        "documentSymbolProvider": True,
                        "hoverProvider": True,
                        "definitionProvider": True,
                        "referencesProvider": True,
                        "renameProvider": True,
                    },
                    "serverInfo": {"name": "worst-lsp", "version": "0.4.0"},
                },
            })
        elif method == "textDocument/didOpen":
            td = params.get("textDocument") or {}
            uri = td.get("uri", "")
            text = td.get("text", "")
            docs[uri] = text
            run_diagnostics(worst_bin, uri, text)
        elif method == "textDocument/didChange":
            td = params.get("textDocument") or {}
            uri = td.get("uri", "")
            changes = params.get("contentChanges") or []
            if changes:
                text = changes[-1].get("text", "")
                docs[uri] = text
                run_diagnostics(worst_bin, uri, text)
        elif method == "textDocument/completion":
            items = [{"label": k, "kind": 14} for k in KEYWORDS]
            items += [{"label": t, "kind": 25} for t in TYPES]
            items += [{"label": m, "kind": 9, "detail": f"std/{m}.wr"} for m in std_mods]
            send_msg({"jsonrpc": "2.0", "id": mid, "result": {"isIncomplete": False, "items": items}})
        elif method == "textDocument/documentSymbol":
            uri = (params.get("textDocument") or {}).get("uri", "")
            syms = index_symbols(docs.get(uri, ""), uri)
            out = [{
                "name": s["name"],
                "kind": s["kind"],
                "location": {
                    "uri": uri,
                    "range": {
                        "start": {"line": s["line"], "character": s["col"]},
                        "end": {"line": s["line"], "character": s["col"] + len(s["name"])},
                    },
                },
            } for s in syms]
            send_msg({"jsonrpc": "2.0", "id": mid, "result": out})
        elif method == "textDocument/hover":
            uri = (params.get("textDocument") or {}).get("uri", "")
            pos = params.get("position") or {}
            text = docs.get(uri, "")
            w = word_at(text, pos.get("line", -1), pos.get("character", -1))
            hit = next((s for doc_uri, doc_text in docs.items()
                        for s in index_symbols(doc_text, doc_uri) if s["name"] == w), None)
            if not hit:
                hit = next((s for s in std_syms if s["name"] == w), None)
            if hit:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": {
                    "contents": {"kind": "markdown", "value": f"```worst\n{hit['signature']}\n```"}
                }})
            else:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "textDocument/definition":
            uri = (params.get("textDocument") or {}).get("uri", "")
            pos = params.get("position") or {}
            text = docs.get(uri, "")
            w = word_at(text, pos.get("line", -1), pos.get("character", -1))
            hit = next((s for doc_uri, doc_text in docs.items()
                        for s in index_symbols(doc_text, doc_uri) if s["name"] == w), None)
            if not hit:
                hit = next((s for s in std_syms if s["name"] == w), None)
            if hit:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": {
                    "uri": hit["uri"],
                    "range": {
                        "start": {"line": hit["line"], "character": hit["col"]},
                        "end": {"line": hit["line"], "character": hit["col"] + len(hit["name"])},
                    },
                }})
            else:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "textDocument/references":
            uri = (params.get("textDocument") or {}).get("uri", "")
            pos = params.get("position") or {}
            text = docs.get(uri, "")
            w = word_at(text, pos.get("line", -1), pos.get("character", -1))
            if w:
                locs = []
                for doc_uri, doc_text in docs.items():
                    locs.extend({"uri": doc_uri, "range": r}
                                for r in find_occurrences(doc_text, w))
                send_msg({"jsonrpc": "2.0", "id": mid, "result": locs})
            else:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": []})
        elif method == "textDocument/rename":
            uri = (params.get("textDocument") or {}).get("uri", "")
            pos = params.get("position") or {}
            new_name = params.get("newName", "")
            text = docs.get(uri, "")
            w = word_at(text, pos.get("line", -1), pos.get("character", -1))
            if w and new_name and IDENT_RE.fullmatch(new_name):
                changes = {}
                for doc_uri, doc_text in docs.items():
                    edits = [{"range": r, "newText": new_name}
                             for r in find_occurrences(doc_text, w)]
                    if edits:
                        changes[doc_uri] = edits
                send_msg({"jsonrpc": "2.0", "id": mid, "result": {"changes": changes}})
            else:
                send_msg({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "shutdown":
            shutdown_seen = True
            send_msg({"jsonrpc": "2.0", "id": mid, "result": None})
        elif method == "exit":
            sys.exit(0 if shutdown_seen else 1)


if __name__ == "__main__":
    main()
