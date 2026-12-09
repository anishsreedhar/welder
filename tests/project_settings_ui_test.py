"""Capture Project Settings tabs using the real Windows editor and isolated user settings."""
import json, os, subprocess, sys
from pathlib import Path
exe=Path(sys.argv[1]).resolve(); out=Path(sys.argv[2]).resolve();out.mkdir(parents=True,exist_ok=True)
fixture=out/'project.weld'
fixture.write_text(json.dumps({'format':{'width':2048,'height':1556,'name':'2K_Super_35(full-ap)'},'frame_range':[1001,1022],'fps':24,'project':{'name':'project.weld','settings':{}},'nodes':[]}))
for tab in ['Root','Color','Views','Python','Font','User']:
    folder=out/tab
    settings=folder/'appdata'/'Welder'/'settings.json';settings.parent.mkdir(parents=True,exist_ok=True)
    settings.write_text(json.dumps({'mcp_enabled':False,'check_updates':False,'preferences':{'splash_enabled':False,'ui_font':'Verdana','ui_font_size':11}}))
    env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
    env.update(APPDATA=str(folder/'appdata'),LOCALAPPDATA=str(folder/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE='Properties',STRATA_TEST_PROJECT_TAB=tab)
    with (out/(tab+'.log')).open('w') as log:
        subprocess.run([str(exe),str(fixture),'--size','640x940','--props','\x01Project Settings','--screenshot',str(out/(tab+'.png'))],env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=90)
    assert (out/(tab+'.png')).stat().st_size>8000
    print(tab, 'captured',flush=True)

# Drive real widgets, save through the editor's shortcut, then inspect the saved comp.
for tab,point,key,expected in [('User',(127,143),'exr_approved',True),('Font',(127,166),'system_fonts',False),('Views',(74,145),'views',None)]:
    folder=out/('edit-'+tab);folder.mkdir(parents=True,exist_ok=True)
    comp=folder/'edited.weld';comp.write_text(fixture.read_text())
    env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
    env.update(APPDATA=str(out/tab/'appdata'),LOCALAPPDATA=str(out/tab/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE='Properties',STRATA_TEST_PROJECT_TAB=tab,
               STRATA_TEST_MOUSE=json.dumps([[20,*point,True],[21,*point,False]]),STRATA_TEST_KEYS='wait;key=ctrl+s;wait;wait')
    with (folder/'run.log').open('w') as log:
        subprocess.run([str(exe),str(comp),'--size','640x940','--props','\x01Project Settings','--screenshot',str(folder/'edited.png')],env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=90)
    settings=json.loads(comp.read_text()).get('project',{}).get('settings',{})
    assert key in settings, (tab,settings)
    if expected is not None: assert settings[key]==expected,(tab,settings)
    else: assert len(settings[key])==2 and settings[key][0]['name']=='main',(tab,settings)
    print(tab,'widget edit and save passed',flush=True)

folder=out/'active-text-save';folder.mkdir(parents=True,exist_ok=True)
comp=folder/'edited.weld';comp.write_text(fixture.read_text())
env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
env.update(APPDATA=str(out/'User'/'appdata'),LOCALAPPDATA=str(out/'User'/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE='Properties',STRATA_TEST_PROJECT_TAB='User',
           STRATA_TEST_MOUSE=json.dumps([[20,220,166,True],[21,220,166,False]]),STRATA_TEST_KEYS='wait;type=Review pending;key=ctrl+s;wait;wait')
with (folder/'run.log').open('w') as log:
    subprocess.run([str(exe),str(comp),'--size','640x940','--props','\x01Project Settings','--screenshot',str(folder/'edited.png')],env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=90)
assert json.loads(comp.read_text())['project']['settings']['review_status']=='Review pending'
print('Save while typing passed',flush=True)
