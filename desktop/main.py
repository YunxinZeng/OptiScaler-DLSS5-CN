import ctypes
import json
import os
import queue
import sys
import threading
import webbrowser
from pathlib import Path
from types import SimpleNamespace
import tkinter as tk
from tkinter import filedialog, messagebox
from PIL import ImageTk
import art
import updates as up
import re
BASE=Path(getattr(sys,"_MEIPASS",Path(__file__).resolve().parents[1]))
sys.path.insert(0,str(BASE/"deploy"))
import install as engine
import model
engine.HERE=BASE/"payload"
STATE=Path(os.environ["LOCALAPPDATA"])/"OptiScaler-CN"/"settings.json"
BG="#0c1119"
SIDE="#101721"
CARD="#151e2a"
LINE="#253140"
LIGHT="#edf3fc"
MUTED="#99aabd"
MINT="#73edc6"
WARN="#ffbd77"
PAGES=["安装管理","模型检测","设置与更新"]
class App:
    def __init__(self,root):
        self.root=root
        self.s=min(1.75,root.winfo_screenwidth()/1060,root.winfo_screenheight()/760,
                   max(1,ctypes.windll.user32.GetDpiForWindow(root.winfo_id())/96))
        self.q=queue.Queue()
        self.busy=""
        self.page=0
        self.buttons=[]
        self.status="首次使用，请先到「模型检测」选择模型来源"
        self.error=False
        self.release=None
        self.progress=0
        self.model=None
        self.modelver=""
        self.chosen=None
        self.verified=False
        self.game=None
        self.remember=True
        try:
            cfg=json.loads(STATE.read_text("utf8"))
            self.remember=cfg.get("remember",True)
            if self.remember and cfg.get("game") and Path(cfg["game"]).is_file():
                self.game=Path(cfg["game"])
        except (OSError,ValueError,AttributeError,TypeError):pass
        root.title("OptiScaler  ·  DLSS 5 简体中文版")
        root.configure(bg=BG)
        root.resizable(False,False)
        self.icon=ImageTk.PhotoImage(art.logo())
        root.iconphoto(True,self.icon)
        self.brand=ImageTk.PhotoImage(art.logo().resize((self.p(40),self.p(40))))
        self.wave=ImageTk.PhotoImage(art.ribbon(self.p(716),self.p(154)))
        self.c=tk.Canvas(root,width=self.p(1000),height=self.p(650),highlightthickness=0,bg=BG)
        self.c.pack()
        self.c.bind("<Button-1>",self.click)
        self.c.bind("<Motion>",self.hover)
        root.protocol("WM_DELETE_WINDOW",self.close)
        root.bind("<Control-o>",lambda e:self.choose() if not self.busy else None)
        for i in range(3):root.bind(f"<Control-Key-{i+1}>",lambda e,j=i:self.switch(j))
        self.draw()
        root.after(80,self.tick)
        root.after(180,self.initial)
    def initial(self):
        cache=Path(os.environ["LOCALAPPDATA"])/"RHI/DLSS-NR"
        if not self.busy and not self.verified and (self.game or cache.is_dir()):self.check(False)
        elif not self.busy and not self.verified:self.switch(1)
    def p(self,x):return int(round(x*self.s))
    def box(self,x,y,w,h,color=CARD,r=14,border=None):
        a,b,c,d=map(self.p,(x,y,x+w,y+h))
        r=self.p(r)
        self.c.create_polygon(a+r,b,c-r,b,c,b,c,b+r,c,d-r,c,d,c-r,d,a+r,d,a,d,a,d-r,a,b+r,a,b,
           smooth=True,splinesteps=22,fill=color,outline=border or color,width=1)
    def text(self,x,y,s,size=14,color=LIGHT,bold=False,anchor="w",font="Microsoft YaHei UI",width=0):
        return self.c.create_text(self.p(x),self.p(y),text=s,fill=color,anchor=anchor,
            font=(font,-self.p(size),"bold" if bold else "normal"),width=self.p(width))
    def symbol(self,x,y,char,size=18,color=MUTED):
        self.text(x,y,char,size,color,anchor="center",font="Segoe MDL2 Assets")
    def hot(self,x,y,w,h,fn):
        self.buttons.append((x,y,x+w,y+h,fn))
    def button(self,x,y,w,title,fn,primary=False,disabled=False,icon=None):
        off=disabled or bool(self.busy)
        fill="#202b38" if off else MINT if primary else "#263444"
        ink="#7e90a3" if off else BG if primary else LIGHT
        self.box(x,y,w,42,fill,10)
        if icon:self.symbol(x+25,y+21,icon,16,ink)
        self.text(x+w/2+(10 if icon else 0),y+21,title,14,ink,True,"center")
        if not off:self.hot(x,y,w,42,fn)
    def target(self,e):
        return next((fn for x,y,a,b,fn in self.buttons if self.p(x)<=e.x<=self.p(a) and self.p(y)<=e.y<=self.p(b)),None)
    def click(self,e):
        fn=self.target(e)
        if fn:fn()
    def hover(self,e):
        self.c.config(cursor="hand2" if self.target(e) else "arrow")
    def switch(self,i):
        self.page=i
        self.draw()
    def draw(self):
        self.buttons.clear()
        self.c.delete("all")
        self.c.create_rectangle(0,0,self.p(216),self.p(650),fill=SIDE,outline="")
        self.c.create_image(self.p(23),self.p(32),image=self.brand,anchor="nw")
        self.text(74,44,"OptiScaler",21,LIGHT,True,font="Segoe UI")
        self.text(75,66,"DLSS 5   /   简体中文",12,MUTED)
        self.text(28,122,"工作区",12,MUTED,True)
        for i,(title,icon) in enumerate(zip(PAGES,("\ue7fc","\ue9d9","\ue713"))):
            y=145+58*i
            active=i==self.page
            if active:
                self.box(15,y,186,48,"#183430",10)
                self.box(15,y+13,3,22,MINT,1)
            color=MINT if active else MUTED
            self.symbol(43,y+24,icon,18,color)
            self.text(66,y+24,title,15,color,active)
            self.hot(15,y,186,48,lambda j=i:self.switch(j))
        self.symbol(40,550,"\ue774")
        self.text(63,550,"项目主页",14,MUTED)
        self.symbol(177,550,"\ue8a7",13)
        self.hot(20,530,170,40,lambda:webbrowser.open(up.HOME))
        self.box(24,586,168,1,LINE,0)
        self.text(26,614,"v"+up.VERSION,14,LIGHT,True,font="Segoe UI")
        self.text(191,614,"Windows x64",12,MUTED,anchor="e")
        self.text(250,48,"选择模型来源" if self.page==1 and not self.verified else PAGES[self.page],26,LIGHT,True)
        self.text(964,48,"SKYNIZZ    /    v1.3.0",13,MUTED,True,"e","Segoe UI")
        [self.home,self.models,self.settings][self.page]()
        self.box(250,577,716,1,LINE,0)
        color=WARN if self.error and not self.busy else MINT
        self.symbol(262,611,"\ue895" if self.busy else "\ue7ba" if self.error else "\ue946",17,color)
        msg=self.busy or self.status
        self.text(282,611,self.short(msg.split("\n")[0],43),13,color if self.error else MUTED)
        self.text(960,611,"查看详情",13,MINT,anchor="e")
        self.hot(889,590,78,40,lambda:messagebox.showinfo("操作详情",self.busy or self.status))
    @staticmethod
    def short(s,n):return s if len(s)<=n else s[:n//2]+"…"+s[-n//2:]
    def home(self):
        self.c.create_image(self.p(250),self.p(88),image=self.wave,anchor="nw")
        self.text(275,120,"NEURAL   RENDERING",12,MINT,True,font="Segoe UI")
        self.text(274,162,"DLSS 5 神经渲染",30,LIGHT,True)
        self.text(276,207,"简体中文面板    /    游戏内按 Insert 打开",14,"#c6d6e2")
        self.box(250,262,716,115,border=LINE)
        self.symbol(281,295,"\ue7fc",20,MINT)
        self.text(304,295,"目标游戏",16,LIGHT,True)
        self.text(276,337,self.short(str(self.game),44) if self.game else "选择游戏实际运行的 .exe 文件",14,MUTED)
        self.button(810,298,132,"更换游戏" if self.game else "选择游戏",self.choose,not self.game,icon="\ue8b7")
        installed=bool(self.game and (self.game.parent/engine.MARKER).is_file())
        for x,title,value,icon,ok in [
            (250,"模型状态",self.modelver+"  ·  签名有效" if self.verified else "点击选择模型来源  →","\ue9d9",self.verified),
            (618,"安装记录","已登记" if installed else "未登记" if self.game else "尚未选择游戏","\ue896",installed)]:
            self.box(x,396,348,90,border=LINE)
            self.symbol(x+32,440,icon,23,MINT if ok else MUTED)
            self.text(x+60,423,title,13,MUTED)
            self.text(x+60,455,value,16,MINT if ok else LIGHT,True)
        self.hot(250,396,348,90,lambda:self.switch(1))
        self.button(250,512,145,"检测依赖",self.check)
        self.button(408,512,125,"卸载",self.remove,disabled=not installed)
        if not self.verified and not self.busy:
            self.button(752,512,214,"选择模型来源",lambda:self.switch(1),True)
        else:self.button(752,512,214,"更新安装" if installed else "安装到游戏",self.apply,True,not self.game,"\ue896")
    def models(self):
        self.box(250,88,716,174,border=LINE)
        self.symbol(294,135,"\ue73e" if self.verified else "\ue9d9",31,MINT)
        self.text(330,123,"已验证 NVIDIA 签名" if self.verified else "第 1 步  ·  选择获取方式",20,LIGHT,True)
        self.text(330,155,"nvngx_dlssnr.dll   ·   "+(self.modelver or "需要 x64 神经渲染模型"),14,MUTED)
        self.button(276,194,160,"本机自动查找",self.auto,False,icon="\ue721")
        self.button(450,194,144,"选择 DLL",self.pickmodel)
        self.button(607,194,151,"导入缓存",self.cache)
        self.button(772,194,164,"从 RHI 下载",self.obtain,True)
        self.box(250,284,716,268,border=LINE)
        self.text(276,317,"模型位置",16,LIGHT,True)
        self.text(276,368,self.short(str(self.model or self.chosen or "优先检查游戏目录和本机 RHI 缓存").replace(os.environ["LOCALAPPDATA"],"%LOCALAPPDATA%"),82),14,MUTED,width=653)
        self.box(276,404,660,1,LINE,0)
        self.text(276,438,"RHI 社区镜像   /   310.9.16 NVIDIA 原版   /   176.1 MiB",15,LIGHT,True)
        self.text(276,484,"没有文件？点击「从 RHI 下载」并确认来源。程序会自动下载、解压、核对 SHA-256 与 NVIDIA 签名，验证通过后存入缓存。模型属于 NVIDIA，未随开源程序分发。",14,MUTED,width=640)
        if self.progress and not self.release:self.box(276,527,660*self.progress,4,MINT,2)
        if self.verified:self.button(766,296,175,"下一步 · 安装管理",lambda:self.switch(0),True)
        else:self.button(766,296,175,"查看来源 ↗",lambda:webbrowser.open(model.PAGE))
    def settings(self):
        self.box(250,88,716,240,border=LINE)
        self.text(276,123,"软件更新",18,LIGHT,True)
        self.text(276,159,"当前版本    v"+up.VERSION+"     ·     GitHub 正式版",14,MUTED)
        self.text(276,193,"来源    "+up.REPO,14,MUTED)
        self.button(276,232,150,"检测更新",self.update,True,icon="\ue72c")
        self.button(440,232,174,"下载 "+self.release[0] if self.release else "下载最新版",self.save,disabled=not self.release)
        self.button(763,232,175,"查看发行说明",lambda:webbrowser.open(up.HOME+"/releases"))
        self.text(276,301,"仅在手动检查时访问 GitHub。下载后验证 SHA-256，不自动启动。",13,MUTED)
        if self.progress and self.release:self.box(254,325,708*self.progress,3,MINT,1)
        self.box(250,347,716,104,border=LINE)
        self.text(276,380,"记住游戏路径",16,LIGHT,True)
        self.text(276,415,"仅保存在当前 Windows 用户的本地配置中。",14,MUTED)
        self.box(884,386,50,26,MINT if self.remember else LINE,13)
        self.box(909 if self.remember else 888,390,18,18,BG if self.remember else MUTED,9)
        self.hot(880,380,60,40,self.toggle)
        self.text(252,493,"关于此版本",15,LIGHT,True)
        self.text(252,531,"基于 Skynizz / OptiScaler-DLSS5   ·   GPL-3.0   ·   社区汉化",14,MUTED)

    def prefs(self):
        try:
            STATE.parent.mkdir(parents=True,exist_ok=True)
            STATE.write_text(json.dumps({"remember":self.remember,"game":str(self.game) if self.game and self.remember else ""}),"utf8")
        except OSError as e:messagebox.showwarning("无法保存偏好",str(e))
    def toggle(self):
        self.remember=not self.remember
        self.prefs()
        self.draw()
    def close(self):
        if self.busy:
            messagebox.showinfo("正在处理","请在当前操作结束后再关闭窗口。")
        else:self.root.destroy()
    def run(self,label,work,done):
        if self.busy:return
        self.busy=label
        self.error=False
        self.draw()
        def task():
            try:self.q.put(("ok",done,work()))
            except Exception as e:self.q.put(("fail",None,str(e)))
        threading.Thread(target=task,daemon=True).start()
    def tick(self):
        while not self.q.empty():
            action,done,data=self.q.get_nowait()
            if action=="progress":
                self.progress=data
                self.busy=f"正在下载   {data:.0%}" if data<1 else "下载完成，正在校验文件…"
            else:
                self.progress=0
                self.busy=""
                self.error=action=="fail"
                if self.error:
                    self.status=data
                    if not self.verified and ("模型" in data or "nvngx_dlssnr" in data):self.page=1
                else:done(data)
            self.draw()
        self.root.after(80,self.tick)
    def choose(self):
        path=filedialog.askopenfilename(title="选择游戏主程序",filetypes=[("游戏程序","*.exe")])
        if not path:return
        file=Path(path).resolve()
        if not file.is_file() or file.suffix.lower()!=".exe" or file==Path(sys.executable).resolve() or (file.parent/"OptiScaler.dll").exists() and (file.parent/"install.py").exists():
            messagebox.showwarning("选择游戏","请指定真实游戏主程序，不要选择安装器。")
            return
        self.game=file
        self.prefs()
        self.check()
    def auto(self):
        self.chosen=None
        self.check()
    def obtain(self):
        if not messagebox.askokcancel("第 2 步 · 确认下载来源",
            "来源    GitHub / RankFTW / rhi-repo\n版本    310.9.16-nvidia（176.1 MiB）\n\n这是第三方社区镜像，模型为 NVIDIA 专有文件。仅在有权使用时继续。\n\n点击确定，自动下载、验证并导入本机 RHI 缓存。不会覆盖不同的同名模型。",default="cancel"):return
        self.release=None
        def done(data):
            self.chosen=data[0]
            self.checked(data)
            self.status="模型已就绪，请点击「下一步 · 安装管理」。\n"+str(data[0])+"\nSHA-256  "+data[1]
        last=-1
        def update(n):
            nonlocal last
            if int(n*100)>last:
                last=int(n*100)
                self.q.put(("progress",None,n))
        self.run("正在连接 GitHub 上的 RHI 镜像…",lambda:model.acquire(update),done)
    def cache(self):
        path=filedialog.askopenfilename(title="导入 RHI 缓存",filetypes=[("模型或压缩包","*.zip *.dll")])
        if not path:return
        self.verified=False
        self.model=None
        self.modelver=""
        self.release=None
        def done(data):
            self.chosen=data[0]
            self.checked(data)
            self.status="已验证并存入 RHI 缓存。\n"+str(data[0])+"\nSHA-256  "+data[1]
        self.run("正在校验文件并导入本机缓存…",lambda:model.import_model(path),done)
    def pickmodel(self):
        file=filedialog.askopenfilename(title="选择 NVIDIA 模型",filetypes=[("神经渲染模型","nvngx_dlssnr.dll"),("动态链接库","*.dll")])
        if file:
            self.chosen=Path(file)
            self.check()
    def inspect(self,full=True):
        engine.dependencies()
        game=self.game.parent if self.game else engine.HERE
        if full:
            model,digest=engine.find_model(game,self.chosen,False)
        else:
            cache=Path(os.environ["LOCALAPPDATA"])/"RHI/DLSS-NR"
            local=game/engine.MODEL
            if local.is_file():
                model=local
                digest=engine.valid_model(model)[0]
            else:
                hits=[]
                for path in cache.rglob(engine.MODEL):
                    try:
                        sha,ver=engine.valid_model(path)
                        hits.append((ver,path,sha))
                    except (ValueError,OSError):continue
                if not hits:raise ValueError("未发现有效缓存。请在模型检测中自动查找或选择文件。")
                _,model,digest=max(hits)
        existing=game/engine.MODEL
        if existing.exists() and engine.sha(existing)!=digest:
            raise ValueError("游戏已有不同的同名模型，请先备份并核对。")
        version=".".join(re.findall(r"\d+",engine.metadata(model)["version"])[:4])
        return model,digest,version
    def checked(self,result):
        self.model,digest,self.modelver=result
        self.verified=True
        self.status="依赖检查通过，运行效果以游戏日志为准。\n"+str(self.model)+"\nSHA-256  "+digest
    def check(self,full=True):
        self.verified=False
        self.model=None
        self.modelver=""
        self.run("正在检查运行库、模型接口和 NVIDIA 数字签名…",lambda:self.inspect(full),self.checked)
    def apply(self):
        if not self.game or not self.game.is_file():return messagebox.showwarning("未找到游戏","请重新选择游戏主程序。")
        game=self.game.parent
        if not messagebox.askokcancel("确认安装",f"将主库、转发库、配置和已验证模型部署到\n{game}\n\n请关闭游戏。仅用于允许图形插件的游戏，避免联网反作弊环境。"):return
        def deploy():
            result=self.inspect()
            model,digest,_=result
            engine.install(game,model,digest,SimpleNamespace(name="auto",disable=[],reset_ini=False))
            return result
        def finished(result):
            self.checked(result)
            self.status="安装完成。进入游戏启用 DLSS，按 Insert 打开面板。"
        self.verified=False
        self.run("正在复核模型并安装…",deploy,finished)
    def remove(self):
        game=self.game.parent
        if not messagebox.askyesno("确认卸载",f"将移除安装记录中的文件及 OptiScaler.ini，保留游戏原有模型和 RHI 缓存。\n请先备份自定义配置并关闭游戏。\n\n{game}"):return
        def done(_):
            self.status="已卸载，保留本机缓存。"
            self.verified=False
            self.model=None
            self.modelver=""
        self.run("正在核对安装记录并卸载…",lambda:engine.uninstall(game),done)
    def update(self):
        self.release=None
        def done(info):
            self.release=info
            self.status=("发现新版本 " if up.version(info[0])>up.version(up.VERSION) else "当前已是最新版本，正式版 ")+info[0]+"   ·   %.1f MB"%(info[2]/1048576)
        self.run("正在连接 GitHub Releases…",up.latest,done)
    def save(self):
        info=self.release
        dest=filedialog.asksaveasfilename(title="另存为，校验通过后手动运行",initialfile="OptiScaler-CN-"+info[0]+"-x64.exe",defaultextension=".exe",filetypes=[("程序","*.exe")])
        if not dest:return
        def done(_):
            self.status="下载完成，SHA-256 校验通过。\n"+dest
            messagebox.showinfo("下载完成",self.status)
        self.run("正在下载…",lambda:up.download(info,dest,lambda n:self.q.put(("progress",None,n))),done)

if __name__=="__main__":
    ctypes.windll.user32.SetProcessDPIAware()
    root=tk.Tk()
    App(root)
    root.mainloop()



