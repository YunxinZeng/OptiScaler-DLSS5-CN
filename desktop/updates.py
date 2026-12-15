"""Manual release check. Only GitHub-hosted stable releases, never auto-run."""
import hashlib
import json
import os
import re
import tempfile
import urllib.request as http
from pathlib import Path
from urllib.parse import urlsplit
from urllib.error import HTTPError

REPO = "YunxinZeng/OptiScaler-DLSS5-CN"
VERSION = "1.3.0.2"
HOME = "https://github.com/" + REPO
LATEST = "https://api.github.com/repos/" + REPO + "/releases/latest"
ASSET = "OptiScaler-CN-x64.exe"

def version(tag):
    if not re.fullmatch(r"v?\d{1,5}(?:\.\d{1,5}){2,3}", tag):
        raise ValueError("发行版本格式异常")
    parts = tuple(map(int, tag.lstrip('v').split('.')))
    return parts + (0,) * (4-len(parts))

class GitHubRedirect(http.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, url):
        u = urlsplit(url)
        if u.scheme != "https" or u.netloc not in {
            "github.com", "api.github.com", "release-assets.githubusercontent.com",
            "objects.githubusercontent.com"
        }:
            raise ValueError("拒绝非 GitHub 下载地址")
        return super().redirect_request(req, fp, code, msg, headers, url)

def fetch(url):
    req = http.Request(url, headers={"User-Agent":"OptiScaler-CN/"+VERSION})
    return http.build_opener(GitHubRedirect()).open(req, timeout=90)

def validate(data):
    tag = data["tag_name"]
    version(tag)
    if data.get("draft") or data.get("prerelease"):
        raise ValueError("尚无可用的正式版")
    url = HOME + "/releases/download/" + tag + "/" + ASSET
    for item in data["assets"]:
        if item["name"] == ASSET and item["browser_download_url"] == url:
            if not re.fullmatch(r"sha256:[0-9a-f]{64}",item.get("digest") or ""):
                raise ValueError("发行文件缺少 GitHub SHA-256，已停止下载")
            if not 0 < item["size"] < 256*1024**2:
                raise ValueError("发行文件大小异常")
            return tag, url, item["size"], item["digest"][7:]
    raise ValueError("发行版中没有匹配的 Windows x64 安装程序")

def latest():
    try:
        with fetch(LATEST) as f:
            return validate(json.loads(f.read(2_000_000)))
    except HTTPError as e:
        if e.code == 404:
            raise ValueError("暂未找到公开正式版，请稍后重试") from e
        if e.code in (403,429):
            raise ValueError("GitHub 请求受限，请稍后重试") from e
        raise

def download(release, dest, progress):
    tag, url, size, digest = release
    dest = Path(dest)
    if dest.exists():
        raise ValueError("目标文件已存在，请使用新的文件名")
    temp = None
    try:
        with fetch(url) as f, tempfile.NamedTemporaryFile(dir=dest.parent,delete=False,suffix=".part") as t:
            temp = Path(t.name)
            h = hashlib.sha256()
            total = 0
            while chunk := f.read(256*1024):
                total += len(chunk)
                if total > size:
                    raise ValueError("下载超出预期大小")
                t.write(chunk)
                h.update(chunk)
                progress(total/size)
        if total != size or h.hexdigest() != digest:
            raise ValueError("下载不完整或 SHA-256 不符，已丢弃")
        os.rename(temp, dest)  # Windows refuses to replace an existing file.
    finally:
        if temp:
            temp.unlink(missing_ok=True)


