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


URL=PAGE.replace("/tag/","/download/")+"/nvngx_dlssnr_310.9.16-nvidia.zip"
SIZE=184678049

def acquire(progress):
    import updates
    import urllib.request as http
    import concurrent.futures as futures
    import threading
    import time
    class NoRange(Exception):pass
    with tempfile.TemporaryDirectory(prefix="OptiScaler-") as folder:
        path=Path(folder)/"310.9.16.zip"
        block=4*1024**2
        count=(SIZE+block-1)//block
        sizes=[0]*count
        lock=threading.Lock()
        stop=threading.Event()
        def part(i):
            start=i*block
            end=min(SIZE,start+block)-1
            for attempt in range(4):
                if stop.is_set():return
                pos=start+sizes[i]
                req=http.Request(URL,headers={"Range":f"bytes={pos}-{end}","User-Agent":"OptiScaler-CN/"+updates.VERSION})
                try:
                    with http.build_opener(updates.GitHubRedirect()).open(req,timeout=35) as f:
                        if f.status==200:raise NoRange()
                        if f.status!=206 or f.headers.get("Content-Range")!=f"bytes {pos}-{end}/{SIZE}":
                            raise ValueError("服务器返回了错误的下载区间")
                        with path.open("r+b") as out:
                            out.seek(pos)
                            while pos<=end:
                                if stop.is_set():return
                                data=f.read(min(131072,end+1-pos))
                                if not data:raise IOError("下载中断")
                                out.write(data)
                                pos+=len(data)
                                with lock:
                                    sizes[i]+=len(data)
                                    progress(sum(sizes)/SIZE)
                    return
                except NoRange:
                    stop.set()
                    raise
                except OSError as exc:
                    if attempt==3:
                        stop.set()
                        raise ValueError("连接 GitHub 失败，请稍后重试或导入本地 ZIP") from exc
                    time.sleep(2**attempt)
        try:
            with path.open("xb") as out:out.truncate(SIZE)
            with futures.ThreadPoolExecutor(max_workers=6) as pool:
                for result in futures.as_completed([pool.submit(part,i) for i in range(count)]):
                    result.result()
        except NoRange:
            path.unlink()
            updates.download(("310.9.16",URL,SIZE,ZIP_SHA),path,progress)
        return import_model(path)

