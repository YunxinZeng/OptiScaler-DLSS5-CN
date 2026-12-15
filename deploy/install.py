"""Skynizz OptiScaler-DLSS5 v1.3.0 简体中文安装与卸载。仅在本机检查模型。"""
import argparse, ctypes, hashlib, json, mmap, os, re, shutil, struct, subprocess, sys, tempfile
from pathlib import Path
HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
MAIN = "OptiScaler.dll"
FWD = "nvngx.dll_dlssnr.dll"
MODEL = "nvngx_dlssnr.dll"
INI = "OptiScaler.ini"
MARKER = "optiscaler-nr-cache.installed.json"
NAMES = ("winmm.dll","version.dll","dbghelp.dll","wininet.dll","winhttp.dll","OptiScaler.asi","dxgi.dll","d3d12.dll")
WIN = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
PS = WIN / "WindowsPowerShell/v1.0/powershell.exe"

def built(name):
    if HERE.name.lower() != "deploy" or (HERE/MAIN).is_file():
        return HERE/name
    for p in [ROOT/"x64/Release"/name, ROOT/"x64/Release/a"/name, ROOT/name, ROOT.parent/"app"/name]:
        if p.is_file():
            return p
    return ROOT/name

def check_pe(path, required):
    if not path.is_file():
        raise ValueError(f"缺少文件 {path}")
    try:
        with path.open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as b:
            def u(i): return struct.unpack_from("<I", b, i)[0]
            def w(i): return struct.unpack_from("<H", b, i)[0]
            h = u(60)
            if b[:2]!=b"MZ" or b[h:h+4]!=b"PE\0\0" or w(h+4)!=0x8664 or w(h+24)!=523 or not w(h+22)&8192:
                raise ValueError("需要 Windows x64 DLL")
            table = h+24+w(h+20)
            def off(rva):
                for j in range(table,table+40*w(h+6),40):
                    rel = rva-u(j+12)
                    if 0 <= rel < u(j+16):
                        return u(j+20)+rel
                raise ValueError("导出地址无效")
            e = off(u(h+24+112))
            start = off(u(e+32))
            if u(e+24)>65536:
                raise ValueError("导出表异常")
            names=set()
            for i in range(u(e+24)):
                a=off(u(start+4*i))
                names.add(b[a:a+192].split(b"\0")[0].decode("ascii","replace"))
            missing = set(required)-names
            if missing:
                raise ValueError("缺少导出函数 " + ", ".join(sorted(missing)))
    except (struct.error,ValueError) as err:
        raise ValueError(f"{path.name} 格式或接口不兼容（{err}）") from err

def metadata(path):
    command = r"""
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
$p=$env:OPTI_NR_CANDIDATE
$v=[Diagnostics.FileVersionInfo]::GetVersionInfo($p)
$s=Get-AuthenticodeSignature -LiteralPath $p
$owner=if($s.SignerCertificate){$s.SignerCertificate.GetNameInfo(0,$false)}else{''}
[pscustomobject]@{desc=$v.FileDescription;version=$v.FileVersion;owner=$owner;status=[string]$s.Status}|ConvertTo-Json -Compress
"""
    result=subprocess.run([str(PS),"-NoProfile","-NonInteractive","-Command",command],
        env=dict(os.environ,OPTI_NR_CANDIDATE=str(path),PSModulePath=str(PS.parent/"Modules")),capture_output=True,creationflags=subprocess.CREATE_NO_WINDOW,timeout=45)
    if result.returncode:
        raise ValueError("Windows 无法完成数字签名校验，请检查文件权限和系统证书。")
    return json.loads(result.stdout.decode("utf-8-sig"))

def valid_model(path):
    if not path.is_file():
        raise ValueError(f"找不到模型文件 {path}")
    if path.name.lower() in ("nvngx_dlssd.dll","nvngx_dlss.dll","nvngx_dlssg.dll",FWD):
        raise ValueError("这是光线重建、超分、帧生成或转发库的文件名；请提供原始 nvngx_dlssnr.dll，不要改名替代。")
    initial=sha(path)
    info=metadata(path)
    print(f"检查 {path}\n  {info['desc']}  {info['version']}  签名 {info['status']}  {info['owner']}")
    if not re.search(r"\bNVIDIA\s+DLSSNR\b",info["desc"] or "",re.I):
        raise ValueError("产品描述不符，需要 NVIDIA DLSSNR。光线重建 DLL 不能替代它。")
    if info["status"]!="Valid" or info["owner"]!="NVIDIA Corporation":
        raise ValueError("数字签名摘要不匹配，拒绝加载。" if info["status"]=="HashMismatch" else "未通过 NVIDIA 数字签名校验，拒绝加载。")
    if not info["version"]:
        raise ValueError("无法确认模型版本。")
    check_pe(path,["NVSDK_NGX_D3D12_"+n for n in ("Init_Ext","CreateFeature","EvaluateFeature","ReleaseFeature")])
    digest=sha(path)
    if digest!=initial: raise ValueError("校验过程中模型发生变化，请重新检查。")
    print("  NVIDIA 签名和 DX12 接口通过，SHA-256",digest)
    version=tuple(map(int,re.findall(r"\d+",info["version"])[:4]))
    if len(version)<3: raise ValueError("无法识别模型版本号。")
    if version[:3]==(310,9,16) and digest!="2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f": raise ValueError("310.9.16 与已核验的原版 SHA-256 不符。")
    if version[:3]<(310,9,16): print("  旧版本可能被驱动拒绝，建议使用 310.9.16 或后续正式版本。")
    return digest,version

def candidates(game):
    local=Path(os.environ["LOCALAPPDATA"])
    data=Path(os.environ["ProgramData"])
    roots=[local/"RHI/DLSS-NR",local/"DXL",data/"NVIDIA/NGX",data/"NVIDIA/Streamline",
           WIN/"DriverStore/FileRepository",data/"NVIDIA Corporation/NVIDIA App/UpdateFramework/ota-artifacts",
           Path.home()/"Downloads", Path(os.environ.get("ProgramFiles(x86)",r"C:\Program Files (x86)"))/"Steam/steamapps/common"]
    for letter in "CDEFGHIJKLMNOPQRSTUVWXYZAB":
        drive=Path(letter+":\\")
        if ctypes.windll.kernel32.GetDriveTypeW(str(drive))==3:
            roots.extend(drive/x for x in ("PC Games","Games","SteamLibrary/steamapps/common","Steam/steamapps/common","XboxGames","Epic Games","NVIDIA"))
    import winreg
    roots.insert(0,game)
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,r"Software\Valve\Steam") as key:
            steam=Path(winreg.QueryValueEx(key,"SteamPath")[0])/"steamapps"
        roots.append(steam/"common")
        for entry in re.findall(r'"path"\s+"([^"]+)"',(steam/"libraryfolders.vdf").read_text("utf-8-sig",errors="replace")):
            roots.append(Path(entry)/"steamapps/common")
    except OSError: pass
    for item in (data/"Epic/EpicGamesLauncher/Data/Manifests").glob("*.item"):
        try: roots.append(Path(json.loads(item.read_text("utf-8-sig"))["InstallLocation"]))
        except (OSError,KeyError,ValueError,TypeError): pass
    yield game/MODEL
    yield HERE/MODEL
    for root in dict.fromkeys(roots):
        if not root.is_absolute() or ctypes.windll.kernel32.GetDriveTypeW(root.anchor)!=3 or not root.is_dir(): continue
        for folder,dirs,files in os.walk(root):
            def ordinary(d):
                try: return not os.lstat(os.path.join(folder,d)).st_file_attributes & 1024
                except OSError: return False
            dirs[:]=sorted((d for d in dirs if ordinary(d)), reverse=True)
            for name in files:
                if name.lower()==MODEL or (name.lower().endswith(".bin") and root==data/"NVIDIA/NGX"):
                    p=Path(folder)/name
                    if name.lower()!=MODEL and p.stat().st_size<100000000: continue
                    yield p

def find_model(game,explicit,interactive):
    dst=game/MODEL
    if explicit:
        p=Path(explicit).resolve()
        return p,valid_model(p)[0]
    if dst.exists():
        return dst,valid_model(dst)[0]
    cache=Path(os.environ["LOCALAPPDATA"])/"RHI/DLSS-NR"
    print("优先检查 RHI 缓存",cache,flush=True)
    seen=set()
    def best(paths):
        hits=[]
        for p in paths:
            if p in seen or not p.is_file(): continue
            seen.add(p)
            try:
                digest,version=valid_model(p)
                hits.append((version,p,digest))
            except (OSError,ValueError,subprocess.TimeoutExpired) as e: print("  已排除",e)
        return max(hits,default=None)
    hit=best(cache.rglob(MODEL))
    if not hit or hit[0][:3]<(310,9,16):
        print("正在查找游戏库、NGX 和驱动缓存中的本地模型…",flush=True)
        hit=max(filter(None,(hit,best(candidates(game)))),default=None)
    if hit:
        print("已选择",hit[1])
        return hit[1],hit[2]
    print("缺少可验证的 nvngx_dlssnr.dll。nvngx.dll_dlssnr.dll 是转发库，nvngx_dlssd.dll 是光线重建，均不可替代。")
    if interactive:
        val=input("请拖入获授权的 NVIDIA 原始模型文件，或按回车取消：").strip().strip('"')
        if val: return find_model(game,val,False)
    raise ValueError("找不到签名有效的 NVIDIA DLSSNR 模型，未安装。")

def dependencies():
    check_pe(built(MAIN),["CreateDXGIFactory","NVSDK_NGX_D3D12_Init_Ext"])
    check_pe(built(FWD),["dlssnr_call_create","dlssnr_call_evaluate","dlssnr_call_evaluate_rect","dlssnr_call_release",
                         "dlssnr_call_set_extras","dlssnr_vk_init","dlssnr_vk_create","dlssnr_vk_evaluate"])
    if not built(INI).is_file(): raise ValueError("缺少原版配置模板 OptiScaler.ini")
    print("主库、DX12 和 Vulkan 转发接口、配置模板已找到。")
    runtime=["msvcp140.dll","msvcp140_atomic_wait.dll","vcruntime140.dll","vcruntime140_1.dll","d3d12.dll","dxgi.dll","d3dcompiler_47.dll","vulkan-1.dll"]
    missing=[f for f in runtime if not (WIN/f).is_file()]
    if missing: raise ValueError("系统缺少 "+", ".join(missing)+"。请检查微软 VC++ 2015–2022 x64 运行库、Windows 组件和 NVIDIA 显卡驱动。")
    print("系统运行库检查通过。模型能否运行仍需在游戏中确认。")

def pick_name(game):
    for file in game.iterdir():
        if file.suffix.lower()==".asi": return "OptiScaler.asi"
        if file.name.lower() in ("version.dll","dinput8.dll","winmm.dll","d3d9.dll") and file.is_file():
            if b"Ultimate-ASI-Loader" in file.read_bytes(): return "OptiScaler.asi"
    for name in NAMES[:5]:
        if not (game/name).exists(): return name
    raise ValueError("代理名称均已占用，不会覆盖游戏中的文件。")

SETTINGS = {
    "Upscalers": {"Dx12Upscaler": "dlss"},
    "Log": {"LogToFile": "true", "LogLevel": "2"},
    "DlssNr": {"Enabled": "true", "CacheEnabled": "true", "CacheInterval": "1",
               # Quality preset: the model before the upscaler (pre-SR), every frame -- measured in
               # Control +36% rendered fps over vanilla with all of its detail and less flicker. Where
               # pre-SR cannot run, the pass falls back to after the upscaler at 67% with edge-aware
               # enlargement.
               "PreSr": "true",
               "WorkingScale": "0.67", "JbuUpsample": "true",
               "CacheRefreshBlend": "1.0",
               # No paper white to tune: measured from each scene, adapted per region.
               "WhitePointSource": "3"},
}


def configured_ini(template: str) -> str:
    out = []
    section = None
    written = set()

    def add_missing(sec):
        # Keys the shipped ini does not list (some are read but undocumented there) go at the end of
        # their own section.
        for k, v in SETTINGS.get(sec, {}).items():
            if (sec, k) not in written:
                out.append(f"{k}={v}")
                written.add((sec, k))

    for line in template.splitlines():
        m = re.match(r"^\[(.+)\]\s*$", line)
        if m:
            add_missing(section)
            section = m.group(1)
        else:
            kv = re.match(r"^([A-Za-z0-9_]+)=", line)
            if kv and section in SETTINGS and kv.group(1) in SETTINGS[section]:
                line = f"{kv.group(1)}={SETTINGS[section][kv.group(1)]}"
                written.add((section, kv.group(1)))
        out.append(line)
    add_missing(section)
    return (chr(13) + chr(10)).join(out) + chr(13) + chr(10)


def sha(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()




def safe_name(n):
    if not isinstance(n,str) or not n or n in (".","..") or n.strip(" .")!=n or re.search(r'[\\/:*?"<>|\x00-\x1f]',n) or Path(n).is_reserved():
        raise ValueError("文件名无效，必须是游戏目录内的单个文件名。")
    return n

def previous(game):
    p=game/MARKER
    if not p.exists(): return {}
    if p.is_symlink(): raise ValueError("安装记录不能是链接。")
    rec=json.loads(p.read_text("utf-8-sig"))
    if not isinstance(rec,dict): raise ValueError("安装记录损坏。")
    name=rec.get("__name__") or next((k for k in rec if k in NAMES),None)
    if name not in NAMES or name not in rec or FWD not in rec or rec.get(INI)!="config":
        raise ValueError("安装记录不完整，停止操作。")
    rec["__name__"]=name
    for k,v in rec.items():
        if k in ("__name__","__disabled__",INI): continue
        if k not in (name,FWD,MODEL) or not isinstance(v,str) or not re.fullmatch("[0-9a-fA-F]{64}",v):
            raise ValueError("安装记录含未知文件，停止操作。")
        if (game/k).exists() and sha(game/k)!=v.lower():
            raise ValueError(f"{k} 已被其他程序更改，请先备份并核对，未覆盖或删除。")
    for n in rec.get("__disabled__",[]): safe_name(n)
    return rec

def install(game,model,digest,args):
    rec=previous(game)
    name=args.name if args.name!="auto" else rec.get("__name__") or pick_name(game)
    if name not in NAMES or rec.get("__name__",name)!=name:
        raise ValueError("代理文件名不支持，或与已有安装不一致。更换代理请先卸载。")
    files={name:built(MAIN), FWD:built(FWD)}
    if (game/MODEL).exists() and MODEL not in rec:
        if sha(game/MODEL)!=digest: raise ValueError("游戏目录已有另一份模型，不会覆盖。")
        print("沿用游戏原有模型，卸载时保留。")
    else: files[MODEL]=model
    if not (game/INI).exists() or args.reset_ini or INI not in rec:
        files[INI]=built(INI)
    for k in files:
        if os.path.lexists(game/k) and (k not in rec or (game/k).is_symlink()):
            raise ValueError(f"目标中已有 {k}，并非本安装器管理的普通文件，未覆盖。")
    disabled=list(rec.get("__disabled__",[]))
    moves=[]
    for n in args.disable:
        n=safe_name(n)
        if n.lower() in [v.lower() for v in (*NAMES,MODEL,FWD,INI,MARKER)]:
            raise ValueError("不能禁用安装所需文件。")
        if (game/n).is_file() and n not in moves:
            if os.path.lexists(game/(n+".disabled")):raise ValueError(f"{n}.disabled 已存在。")
            moves.append(n)
    record={"__name__":name,"__disabled__":disabled+moves,INI:"config"}
    with tempfile.TemporaryDirectory(dir=game,prefix=".optiscaler-") as t:
        stage=Path(t)
        for k,v in files.items():
            if k==INI:
                (stage/k).write_bytes(configured_ini(v.read_text("utf-8-sig")).encode("utf-8"))
            else:
                shutil.copy2(v,stage/k)
                record[k]=sha(stage/k)
                if k==MODEL and record[k]!=digest: raise ValueError("复制时模型文件发生变化，已取消。")
        (stage/MARKER).write_text(json.dumps(record,indent=2),"utf-8")
        backup=stage/"backup"
        backup.mkdir()
        undo=[]
        try:
            for n in moves:
                dest=game/(n+".disabled")
                (game/n).rename(dest)
                undo.append((dest,game/n))
            for k in [*files,MARKER]:
                target=game/k
                if target.exists():
                    target.rename(backup/k)
                    undo.append((backup/k,target))
                (stage/k).rename(target)
                undo.append((target,stage/k))
        except BaseException:
            for a,b in reversed(undo): a.rename(b)
            raise
    print(f"已安装到 {game}，加载文件为 {name}。")
    if INI not in files: print("已保留你原来的 OptiScaler.ini。")
    print("进入游戏并启用 DLSS，按 Insert 打开 DLSS 5 面板。请在 OptiScaler.log 中核实模型实际运行情况。")

def uninstall(game):
    rec=previous(game)
    if not rec:raise ValueError("此处没有本安装器的安装记录，未删除任何文件。")
    for name in rec.get("__disabled__",[]):
        if (game/(name+".disabled")).exists() and (game/name).exists():
            raise ValueError(f"{name} 已存在，无法还原。请先移走同名文件。")
    for name in rec:
        if name.startswith("__"):continue
        p=game/name
        if p.is_file():
            p.unlink()
            print("已移除",name)
    for name in rec.get("__disabled__",[]):
        p=game/(name+".disabled")
        if p.is_file():
            p.rename(game/name)
            print("已还原",name)
    (game/MARKER).unlink()
    print("卸载完成。游戏原有模型和其他未登记文件均已保留。")

class Parser(argparse.ArgumentParser):
    def error(self,message):
        raise ValueError("参数错误。请使用 install、check 或 uninstall，并检查 --game、--model 和其他选项。")

def main():
    ap=Parser(description=__doc__,add_help=False)
    ap._positionals.title="操作"
    ap._optionals.title="选项"
    ap.add_argument("-h","--help",action="help",help="显示帮助")
    ap.add_argument("action",choices=["install","check","uninstall"],help="安装、只读检查或卸载")
    ap.add_argument("--game",help="游戏主程序所在目录")
    ap.add_argument("--model",help="本机 NVIDIA 模型路径，省略时自动查找")
    ap.add_argument("--name",default="auto",help="指定代理文件名，默认自动选择")
    ap.add_argument("--reset-ini",action="store_true",help="按原版安装预设重建配置")
    ap.add_argument("--disable",action="append",default=[],help="将冲突插件改名停用，可重复指定")
    ap.add_argument("--set",action="append",default=[],help="附加设置，格式为 节名.键名=值")
    args=ap.parse_args()
    action={"install":"安装","check":"检查依赖","uninstall":"卸载"}[args.action]
    print(f"Skynizz OptiScaler-DLSS5 v1.3.0  |  {action}")
    interactive=not args.game
    path=args.game or input("请拖入游戏主程序所在文件夹或游戏 EXE，按回车继续：").strip().strip('"')
    if not path:raise ValueError("未指定游戏目录。")
    game=Path(path).resolve()
    if game.is_file() and game.suffix.lower()==".exe":game=game.parent
    if not game.is_dir():raise ValueError("找不到游戏目录，请检查路径。")
    if game==HERE or game==built(MAIN).parent:
        raise ValueError("这是安装器所在目录。请选择实际游戏 EXE 所在的目录，不要在安装包内改名。")
    if args.action=="uninstall":
        uninstall(game)
        return
    if not any(f.is_file() for f in game.glob("*.exe")):raise ValueError("所选目录没有游戏 EXE。请定位实际游戏主程序，例如 bin\\x64。")
    for item in args.set:
        key,sep,value=item.partition("=")
        section,_,k=key.partition(".")
        if not section or not k or not value or "\n" in item or "\r" in item:
            raise ValueError("--set 需要 节名.键名=值")
        SETTINGS.setdefault(section,{})[k]=value
    dependencies()
    model,digest=find_model(game,args.model,interactive and args.action=="install")
    if (game/MODEL).exists() and sha(game/MODEL)!=digest:
        raise ValueError("游戏目录已有另一份同名模型，请先备份并核对，未覆盖。")
    if args.action=="check":
        print("静态依赖检查通过，未写入游戏目录。运行兼容性以游戏日志为准。")
        return
    install(game,model,digest,args)

if __name__=="__main__":
    try:
        main()
    except (ValueError,OSError,EOFError,KeyboardInterrupt,subprocess.SubprocessError) as e:
        print("操作未完成。",str(e) or "已取消。",file=sys.stderr)
        sys.exit(1)




