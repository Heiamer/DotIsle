"""Real packaged runtime: Go owns the center and drives a desktop renderer."""
import argparse
import ctypes
import json
import os
import shutil
import subprocess
from pathlib import Path
from e2e_harness import (  # noqa: F401
    Module,
    Process,
    Runtime,
    WindowCallback,
    center_children,
    children,
    gdi,
    host,
    is_lyrics_worker,
    kernel,
    real_center_window,
    snapshot,
    stop,
    user,
    wait,
    widget_coverage,
    widget_windows,
)

def run(args):
    app=Runtime(args.runtime,args.scratch/'data')
    report={'success':False,'checks':[]}
    try:
        assert not (app.runtime/'LyricIsland.Settings.exe').exists()
        assert not (app.runtime/'dotisle_settings.dll').exists()
        assert (app.runtime/'dotisle_desktop.dll').is_file()
        trace=app.data/'center-startup.json'
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings()
        state=app.launch(env={'DOTISLE_STARTUP_TRACE':str(trace)})
        assert state['centerFrontend']=='go'
        # Overview tiles own their content: the cards must read data and keep their
        # settings without any desktop placement.
        for kind,config in (('weather',{'city':'厦门'}),('storage',{'drive':'C:'}),('worldClock',{'city':'东京'}),('note',{'text':'概览便签'})):
            reply=app.request('overviewWidgetSet',{'kind':kind,'config':config})
            assert reply['success'],reply
        state=app.request('state')
        assert {item['kind'] for item in state['overviewWidgets']}=={'weather','storage','worldClock','note'}
        assert state['desktopWidgets']==[]
        storage=wait(lambda:(app.request('state')['widgetData'].get('overview-storage') or {}).get('free',0)>0,'storage reading for an overview tile')
        assert storage
        assert app.request('state')['widgetData']['overview-worldClock']['clock']
        assert app.request('state')['widgetData'].get('overview-weather') is not None
        report['checks'].append('overview tiles read weather, storage and world clock without desktop widgets')
        ids=[]
        scale=max(1.,user.GetDpiForSystem()/96.)
        step=round(360*scale)
        placements=[(48,80),(48+step,80),(48,80+step)]
        points=[(x+round(48*scale),y+round(48*scale)) for x,y in placements]
        for kind,(x,y) in zip(('focus','note','wireless'),placements):
            reply=app.request('widgetAdd',{'kind':kind,'size':'medium','style':'original'})
            assert reply['success'],reply
            ids.append(reply['id'])
            assert app.request('widgetUpdate',{'id':reply['id'],'x':x,'y':y})['success']
        renderer=wait(lambda:host(app),'desktop renderer launched by the Go center')
        center, = (p['pid'] for p in center_children(app))
        assert renderer != center
        wait(lambda:widget_coverage(renderer,points)==[True,True,True],
             'three widgets have input regions on the real desktop canvas')
        assert all(p['name']!='LyricIsland.Settings.exe' for p in children(app))
        report['checks'].append('one Go center launches a dedicated desktop DLL host; no legacy settings process')
        for size in ('small','large','medium'):
            assert app.request('widgetUpdate',{'id':ids[0],'size':size,'x':placements[0][0],'y':placements[0][1]})['success']
            assert next(v for v in app.request('state')['desktopWidgets'] if v['id']==ids[0])['size']==size
        assert app.request('widgetRemove',{'id':ids[-1]})['success']
        assert not any(v['id']==ids[-1] for v in app.request('state')['desktopWidgets'])
        wait(lambda:widget_coverage(renderer,points)==[True,True,False],'removed widget slot is removed from the canvas')
        assert app.request('settings',{'page':'overview'})['success']
        assert wait(lambda:host(app),'center reopen keeps its widget renderer')==renderer
        def center_ready():
            try:
                return 'first-frame' in json.loads(trace.read_text(encoding='utf-8')) and real_center_window(center)
            except (OSError, ValueError):
                return False
        wait(center_ready, 'real control center window (not an error dialog)')
        report['checks'].append('the hardware-only control center reached its ready frame and became visible')
        dll=ctypes.CDLL(str(app.runtime/'dotisle_desktop.dll'))
        dll.dotisle_desktop_layout.argtypes=[ctypes.c_char_p,ctypes.c_size_t,ctypes.c_void_p,ctypes.c_size_t]
        dll.dotisle_desktop_layout.restype=ctypes.c_ssize_t
        out=ctypes.create_string_buffer(65536)
        n=dll.dotisle_desktop_layout(b'null',4,out,len(out))
        assert n>0
        layout=json.loads(out.raw[:n])['layout']
        layout['enabled']=True
        layout['elements']=[{'element':1,'x':100,'y':28,'width':240}]
        assert app.request('update',{'key':'MusicCustomLayout','value':layout})['success']
        stop(app)
        wait(lambda:not any(p['pid'] in (center, renderer) for p in snapshot(2,0,Process,'Process32')),
             'normal exit releases both center and renderer', seconds=15)
        state=app.start(preserve_settings=True)
        assert state['settings']['MusicCustomLayout']==layout
        assert {p['id'] for p in state['desktopWidgets']}==set(ids[:2])
        assert {item['kind'] for item in state['overviewWidgets']}=={'weather','storage','worldClock','note'}
        renderer=wait(lambda:host(app),'persisted desktop host after restart')
        center, = (p['pid'] for p in center_children(app))
        wait(lambda:widget_coverage(renderer,points)==[True,True,False],'persisted widget slots after restart')
        report['checks'].append('layout and widgets persist; normal exit releases center; restart restores host')
        # A crashed native process used to leave unresponsive widgets forever.
        app.process.terminate()
        app.process.wait(timeout=15)
        app.stop()
        wait(lambda:not any(p['pid'] in (center, renderer) for p in snapshot(2,0,Process,'Process32')),
             'center and renderer exit after their native process terminates',seconds=15)
        assert not widget_windows(renderer)
        state=app.start(preserve_settings=True)
        assert {p['id'] for p in state['desktopWidgets']}==set(ids[:2])
        renderer=wait(lambda:host(app),'fresh host after unexpected native exit')
        wait(lambda:widget_coverage(renderer,points)==[True,True,False],'widgets restored from saved placements after crash')
        report['checks'].append('unexpected native exit releases widget windows and center; restart restores saved widgets')
        # A center from another portable runtime shares the default pipe; it must
        # stop instead of following this instance and opening a second window.
        other=(args.scratch/'other-data').resolve()
        other.mkdir(parents=True,exist_ok=True)
        # This fixture tests data-directory isolation after an explicit synthetic
        # agreement; first-use consent is exercised by its own acceptance run.
        shutil.copy2(app.data/'consent.json',other/'consent.json')
        environment=dict(os.environ,LYRICISLAND_TEST_PIPE=app.pipe.split('\\')[-1])
        stray=subprocess.Popen([str(app.runtime/'LyricIsland.Center.exe'),'--data-dir',str(other)],cwd=app.runtime,env=environment,
            stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,creationflags=subprocess.CREATE_NO_WINDOW)
        wait(lambda:stray.poll() is not None,'center from another data directory exits',seconds=15)
        assert len(center_children(app))==1
        report['checks'].append('a stray center never joins another instance or opens a second window')
        report['success']=True
    except Exception as error:
        report['error']=str(error)
        raise
    finally:
        try:
            if 'stray' in locals() and stray.poll() is None:
                stray.terminate()
                stray.wait(timeout=10)
            stop(app)
        finally:
            args.report.parent.mkdir(parents=True,exist_ok=True)
            args.report.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    return report

if __name__=='__main__':
    ap=argparse.ArgumentParser()
    ap.add_argument('--runtime',type=Path,required=True)
    ap.add_argument('--scratch',type=Path,required=True)
    ap.add_argument('--report',type=Path,required=True)
    print(json.dumps(run(ap.parse_args()),ensure_ascii=False))
