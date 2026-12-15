"""Explicitly import a verified local copy. No model is included in this project."""
import os
import tempfile
import shutil
import zipfile
from pathlib import Path
import install as engine

PAGE="https://github.com/RankFTW/rhi-repo/releases/tag/dlssnr-310.9.16-nvidia"
ZIP_SHA="5277355f0578d36f2a25413d8c7ff4c6f9966cea5bad714305f23b20173e09f6"
DLL_SHA="2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f"

def import_model(file):
    file=Path(file)
    if not file.is_file():raise ValueError("找不到选中的文件")
    root=Path(os.environ["LOCALAPPDATA"])/"RHI/DLSS-NR"
    root.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(dir=root) as folder:
        tmp=Path(folder)/engine.MODEL
        if file.suffix.lower()==".zip":
            if engine.sha(file)!=ZIP_SHA:raise ValueError("ZIP 摘要不符，只能导入指定的 310.9.16-nvidia 原始压缩包")
            with zipfile.ZipFile(file) as z:
                entry=z.getinfo(engine.MODEL)
                if entry.file_size!=266424944:raise ValueError("模型大小不符")
                with z.open(entry) as src,tmp.open("xb") as dst:shutil.copyfileobj(src,dst)
        else:
            if file.name.lower()!=engine.MODEL:raise ValueError("请选择原始 nvngx_dlssnr.dll 或指定 ZIP")
            shutil.copyfile(file,tmp)
        digest,version=engine.valid_model(tmp)
        if version[:3]==(310,9,16) and digest!=DLL_SHA:raise ValueError("310.9.16 模型与已核验的原版摘要不符")
        target=root/".".join(map(str,version[:3]))/engine.MODEL
        target.parent.mkdir(exist_ok=True)
        if target.exists():
            if engine.sha(target)!=digest:raise ValueError("缓存已有不同的同版本文件，未覆盖")
        else:tmp.rename(target)
        return target,digest,".".join(map(str,version))

