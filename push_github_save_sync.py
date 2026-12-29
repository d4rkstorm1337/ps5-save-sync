#!/usr/bin/env python3
"""Pousse PS5 Save Sync (code + release) vers un dépôt GitHub privé.

Usage:
  export GH_TOKEN=ghp_xxx          # PAT classic scope repo, ou fine-grained
                                   # Contents: read/write (+ Administration: write pour créer le dépôt)
  python3 push_github_save_sync.py

Le script :
  1. crée le dépôt privé s'il n'existe pas (ou le passe en privé) ;
  2. pousse le commit courant (HEAD) sur la branche main (configurable) ;
  3. crée/met à jour la release GitHub (tag = v<version>) ;
  4. upload les .pkg, .zip, .elf et SHA256SUMS.

Options utiles :
  --owner LOGIN --repo NOM --branch main --tag v1.0.0
  --build                 lance ./build-fpkg.sh avant de publier
  --dry-run               affiche le plan sans appeler GitHub ni pousser
  --skip-push / --skip-release
  --notes-file FICHIER    notes de release personnalisées
  --draft
"""

from __future__ import annotations

import argparse
import getpass
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://api.github.com"
UPLOADS = "https://uploads.github.com"
ROOT = Path(__file__).resolve().parent


class ApiError(RuntimeError):
    def __init__(self, status: int, message: str, body: str = ""):
        super().__init__(f"GitHub API HTTP {status}: {message}")
        self.status = status
        self.body = body


def run(cmd: list[str], cwd: Path | None = None, check: bool = True,
        secret: str | None = None) -> subprocess.CompletedProcess[str]:
    res = subprocess.run(cmd, cwd=cwd or ROOT, text=True, capture_output=True)
    out = (res.stdout or "") + (res.stderr or "")
    if secret:
        out = out.replace(secret, "***").replace(urllib.parse.quote(secret, safe=""), "***")
    if check and res.returncode != 0:
        raise RuntimeError(f"commande échouée: {' '.join(cmd[:3])}...\n{out.strip()}")
    return subprocess.CompletedProcess(res.args, res.returncode, out, "")


def git(*args: str, check: bool = True, secret: str | None = None) -> str:
    return run(["git", *args], check=check, secret=secret).stdout.strip()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def read_version() -> str:
    text = (ROOT / "src" / "version.h").read_text(encoding="utf-8")
    m = re.search(r'#define\s+PS5SYNC_VERSION\s+"([^"]+)"', text)
    return m.group(1) if m else "0.0.0"


def api_request(token: str, method: str, path_or_url: str, payload: dict | None = None,
                raw: bytes | None = None, content_type: str = "application/json") -> tuple[int, dict | list | str]:
    url = path_or_url if path_or_url.startswith("http") else API + path_or_url
    data = raw
    headers = {
        "Authorization": f"Bearer {token}",
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "push-github-save-sync",
    }
    if raw is None and payload is not None:
        data = json.dumps(payload).encode("utf-8")
    if data is not None:
        headers["Content-Type"] = content_type
    req = urllib.request.Request(url, data=data, method=method, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=120) as resp:
            body = resp.read()
            status = resp.status
            ctype = resp.headers.get("Content-Type", "")
    except urllib.error.HTTPError as e:
        body = e.read().decode("utf-8", "replace")
        try:
            parsed = json.loads(body)
            msg = parsed.get("message", body)
        except Exception:
            msg = body[:400]
        raise ApiError(e.code, msg, body) from None
    except urllib.error.URLError as e:
        raise RuntimeError(f"réseau GitHub indisponible: {e.reason}") from None
    if not body:
        return status, {}
    if "json" in ctype:
        return status, json.loads(body.decode("utf-8"))
    return status, body.decode("utf-8", "replace")


def get_token(arg_token: str | None) -> str:
    token = arg_token or os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if not token and sys.stdin.isatty():
        token = getpass.getpass("Token GitHub (GH_TOKEN) : ").strip()
    if not token:
        raise SystemExit(
            "Token GitHub requis : exporte GH_TOKEN=... (PAT classic avec scope 'repo',\n"
            "ou fine-grained avec Contents read/write + Administration write pour créer le dépôt)."
        )
    return token.strip()


def resolve_owner(token: str, owner_arg: str | None) -> tuple[str, dict]:
    _, user = api_request(token, "GET", "/user")
    login = user.get("login", "") if isinstance(user, dict) else ""
    if not login:
        raise RuntimeError("impossible de lire le compte GitHub (/user)")
    return (owner_arg or os.environ.get("GITHUB_OWNER") or login), user


def ensure_repo(token: str, owner: str, repo: str, private: bool, login: str, description: str,
                dry_run: bool) -> dict:
    path = f"/repos/{owner}/{repo}"
    if dry_run:
        print(f"[repo] (dry-run) création/vérification de {owner}/{repo} ({'privé' if private else 'public'})")
        return {"full_name": f"{owner}/{repo}", "private": private}
    try:
        _, data = api_request(token, "GET", path)
        current_private = bool(data.get("private")) if isinstance(data, dict) else False
        if not dry_run and current_private != private:
            _, data = api_request(token, "PATCH", path, {"private": private})
            print(f"[repo] visibilité ajustée -> {'privé' if private else 'public'} : {owner}/{repo}")
        else:
            print(f"[repo] {owner}/{repo} existe ({'privé' if current_private else 'public'})")
        return data if isinstance(data, dict) else {}
    except ApiError as e:
        if e.status != 404:
            raise
    print(f"[repo] création de {owner}/{repo} ({'privé' if private else 'public'})")
    if dry_run:
        return {"full_name": f"{owner}/{repo}", "private": private}
    payload = {
        "name": repo,
        "description": description,
        "private": private,
        "has_issues": True,
        "has_projects": False,
        "has_wiki": False,
    }
    try:
        if owner.lower() == login.lower():
            _, data = api_request(token, "POST", "/user/repos", payload)
        else:
            _, data = api_request(token, "POST", f"/orgs/{owner}/repos", payload)
        return data
    except ApiError as e:
        if e.status in (403, 422):
            raise SystemExit(
                f"Impossible de créer le dépôt {owner}/{repo} ({e}).\n"
                "Crée-le à la main sur GitHub en privé puis relance ce script."
            ) from None
        raise


def default_assets(version: str) -> list[Path]:
    names = [
        "PS5-Save-Sync-4xx.pkg",
        "PS5-Save-Sync-4xx-appfolder.zip",
        f"PS5-Save-Sync-{version}.elf",
        f"PS5-Save-Sync-4xx-{version}.elf",
        "SHA256SUMS-4xx.txt",
    ]
    return [ROOT / "dist" / n for n in names if (ROOT / "dist" / n).is_file()]


def release_body(version: str, tag: str, assets: list[tuple[Path, str]], notes: str | None) -> str:
    if notes:
        return notes.rstrip() + "\n"
    lines = [
        f"## PS5 Save Sync v{version}",
        "",
        "Application PS5 native/payload pour synchroniser et versionner les sauvegardes PS4/PS5 "
        "vers dossier, WebDAV, S3, FTP ou SFTP.",
        "",
        "### Fichiers",
    ]
    for path, digest in assets:
        lines.append(f"- `{path.name}` — {path.stat().st_size} octets — SHA-256 `{digest}`")
    lines += [
        "",
        "### Installation",
        "- Installer `PS5-Save-Sync-4xx.pkg` (FW 4.00) avec votre gestionnaire FPKG, ou",
        "- décompresser `PS5-Save-Sync-4xx-appfolder.zip` dans le dossier de titre.",
        "- Payload ELF : envoyer via le loader (port 9021).",
        "",
        f"Tag : `{tag}`",
    ]
    return "\n".join(lines) + "\n"


def upload_asset(token: str, upload_url: str, path: Path, name: str, dry_run: bool) -> None:
    if dry_run:
        print(f"[release] (dry-run) upload {name} ({path.stat().st_size} octets)")
        return
    url = upload_url.split("{", 1)[0]
    url += "?name=" + urllib.parse.quote(name)
    data = path.read_bytes()
    _, _ = api_request(token, "POST", url, raw=data, content_type="application/octet-stream")
    print(f"[release] asset envoyé : {name} ({len(data)} octets)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Pousse PS5 Save Sync vers GitHub en privé + release")
    ap.add_argument("--token", help="token GitHub (sinon GH_TOKEN/GITHUB_TOKEN)")
    ap.add_argument("--owner", help="compte ou organisation GitHub (sinon GITHUB_OWNER ou compte du token)")
    ap.add_argument("--repo", default=os.environ.get("GITHUB_REPO", "ps5-save-sync"))
    ap.add_argument("--branch", default="main", help="branche distante à pousser (défaut: main)")
    ap.add_argument("--tag", help="tag de release (défaut: v<version>)")
    ap.add_argument("--title", help="titre de release")
    ap.add_argument("--notes", help="notes de release")
    ap.add_argument("--notes-file", type=Path)
    ap.add_argument("--asset", action="append", type=Path, help="fichier à joindre (répétable)")
    ap.add_argument("--build", action="store_true", help="lance ./build-fpkg.sh avant publication")
    ap.add_argument("--public", action="store_true", help="rend le dépôt public (défaut: privé)")
    ap.add_argument("--draft", action="store_true", help="release en brouillon")
    ap.add_argument("--force", action="store_true", help="force-push (après réécriture d'historique)")
    ap.add_argument("--skip-push", action="store_true", help="ne pousse pas le code")
    ap.add_argument("--skip-release", action="store_true", help="ne crée pas la release")
    ap.add_argument("--allow-dirty", action="store_true", help="autorise un arbre git sale")
    ap.add_argument("--dry-run", action="store_true", help="simulation sans réseau ni push")
    args = ap.parse_args()

    private = not args.public
    if args.build:
        print("[build] ./build-fpkg.sh")
        run(["bash", str(ROOT / "build-fpkg.sh")], check=True)
    try:
        git("rev-parse", "--show-toplevel")
    except RuntimeError:
        raise SystemExit("Ce script doit être lancé depuis le dépôt git ps5-save-sync")
    version = read_version()
    tag = args.tag or f"v{version}"
    title = args.title or f"PS5 Save Sync {tag}"
    commit = git("rev-parse", "HEAD")
    status = git("status", "--porcelain", check=True)
    if status and not args.allow_dirty:
        print("Arbre git non propre :\n" + status)
        raise SystemExit("Committe ou stash tes changements, ou relance avec --allow-dirty.")
    assets = args.asset if args.asset else default_assets(version)
    resolved = [(p if p.is_absolute() else ROOT / p) for p in assets]
    missing = [p for p in resolved if not p.is_file()]
    if missing:
        raise SystemExit("Fichiers absents : " + ", ".join(str(p) for p in missing))
    notes = args.notes
    if args.notes_file:
        notes = args.notes_file.read_text(encoding="utf-8")
    print(f"[plan] dépôt={'privé' if private else 'public'} branche={args.branch} tag={tag} commit={commit[:12]}")
    for p in resolved:
        print(f"[plan] asset {p.name} ({p.stat().st_size} octets)")

    if args.dry_run:
        token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN") or "dry-run"
    else:
        token = get_token(args.token)
    owner, user = resolve_owner(token, args.owner) if not args.dry_run else (
        args.owner or os.environ.get("GITHUB_OWNER") or os.environ.get("USER") or "me", {}
    )
    login = user.get("login", owner) if isinstance(user, dict) else owner
    repo_data = ensure_repo(token, owner, args.repo, private, login,
                            "PS5 Save Sync — synchronisation versionnée des sauvegardes PS4/PS5",
                            args.dry_run)
    full_name = repo_data.get("full_name", f"{owner}/{args.repo}") if isinstance(repo_data, dict) else f"{owner}/{args.repo}"

    if not args.skip_push:
        clean_url = f"https://github.com/{owner}/{args.repo}.git"
        auth_url = f"https://x-access-token:{urllib.parse.quote(token, safe='')}@github.com/{owner}/{args.repo}.git"
        print(f"[git] push HEAD -> {full_name}:{args.branch}")
        if not args.dry_run:
            push_cmd = ["push", "--porcelain"]
            if args.force:
                push_cmd.insert(1, "--force")
            git(*push_cmd, auth_url, f"HEAD:refs/heads/{args.branch}", secret=token)
            if args.force and not args.skip_release:
                git("push", "--force", "--porcelain", auth_url, f"HEAD:refs/tags/{tag}", secret=token)
            existing = git("remote", check=False)
            if "origin" in existing.split():
                git("remote", "set-url", "origin", clean_url, check=False)
            else:
                git("remote", "add", "origin", clean_url, check=False)
            print(f"[git] origin = {clean_url}")

    if not args.skip_release:
        digests = [(p, sha256_file(p)) for p in resolved]
        body = release_body(version, tag, digests, notes)
        release = None
        if not args.dry_run:
            try:
                _, release = api_request(token, "GET",
                                         f"/repos/{full_name}/releases/tags/{urllib.parse.quote(tag, safe='')}")
                print(f"[release] release existante trouvée pour {tag}")
            except ApiError as e:
                if e.status != 404:
                    raise
            if release is None:
                release = {}
        if release is not None and release.get("id"):
            if not args.dry_run:
                _, release = api_request(token, "PATCH", f"/repos/{full_name}/releases/{release['id']}",
                                         {"name": title, "body": body, "draft": bool(args.draft)})
        else:
            payload = {
                "tag_name": tag,
                "target_commitish": commit,
                "name": title,
                "body": body,
                "draft": bool(args.draft),
                "prerelease": False,
            }
            if args.dry_run:
                release = {"id": 0, "upload_url": "https://uploads.github.com/repos/x/releases/0/assets{?name,label}",
                           "html_url": f"https://github.com/{full_name}/releases/tag/{tag}"}
                print(f"[release] (dry-run) création release {tag}")
            else:
                _, release = api_request(token, "POST", f"/repos/{full_name}/releases", payload)
                print(f"[release] créée : {release.get('html_url')}")
        if not isinstance(release, dict):
            raise RuntimeError("réponse de release inattendue")
        upload_url = release.get("upload_url") or ""
        release_id = release.get("id")
        if not args.dry_run and release_id:
            _, existing_assets = api_request(token, "GET", f"/repos/{full_name}/releases/{release_id}/assets")
            if isinstance(existing_assets, list):
                wanted = {p.name for p in resolved} | {"SHA256SUMS.txt"}
                for a in existing_assets:
                    if a.get("name") in wanted:
                        api_request(token, "DELETE", f"/repos/{full_name}/releases/assets/{a['id']}")
        for path, _digest in digests:
            upload_asset(token, upload_url, path, path.name, args.dry_run)
        with tempfile.TemporaryDirectory(prefix="gh-release-") as td:
            sums = Path(td) / "SHA256SUMS.txt"
            lines = [f"{digest}  {path.name}" for path, digest in digests]
            sums.write_text("\n".join(lines) + "\n", encoding="utf-8")
            upload_asset(token, upload_url, sums, "SHA256SUMS.txt", args.dry_run)
        print(f"[release] terminée : https://github.com/{full_name}/releases/tag/{tag}")

    print(f"[ok] dépôt : https://github.com/{full_name}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (ApiError, RuntimeError) as exc:
        print(f"[erreur] {exc}", file=sys.stderr)
        raise SystemExit(1)
