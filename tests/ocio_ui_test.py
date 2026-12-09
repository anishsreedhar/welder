"""Verify enabled OCIO controls and compare real Viewer GPU pixels to CPU display output.
Usage: python tests/ocio_ui_test.py path/to/welder_ui.exe output-directory
"""
import json
import os
from pathlib import Path
import subprocess
import sys
from preferences_ui_test import pixels


def main(exe, output):
    exe=Path(exe).resolve();output=Path(output).resolve();output.mkdir(parents=True,exist_ok=True)
    cli=exe.with_name('welder.exe')
    def environment(name, panel):
        folder=output/name
        settings=folder/'appdata'/'Welder'/'settings.json';settings.parent.mkdir(parents=True,exist_ok=True)
        settings.write_text(json.dumps({'mcp_enabled':False,'check_updates':False,'preferences':{'splash_enabled':False,'ui_font':'Verdana','ui_font_size':11}}))
        env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
        env.update(APPDATA=str(folder/'appdata'),LOCALAPPDATA=str(folder/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE=panel)
        return env
    def run(command, env, log):
        with log.open('w') as stream:
            subprocess.run([str(arg) for arg in command],env=env,stdout=stream,stderr=subprocess.STDOUT,check=True,timeout=120)
    # The OCIO menu item must be clickable, and the saved comp must reflect the selection.
    mode_comp=output/'switch-mode.weld'
    mode_comp.write_text(json.dumps({'format':{'width':16,'height':16},'project':{'settings':{'color_management':'Nuke'}},'nodes':[]}))
    env=environment('switch','Properties')
    env.update(STRATA_TEST_PROJECT_TAB='Color',STRATA_TEST_MOUSE=json.dumps([[20,172,143,True],[21,172,143,False],[40,172,182,True],[41,172,182,False]]),STRATA_TEST_KEYS='wait;wait;wait;wait;key=ctrl+s;wait')
    run([exe,mode_comp,'--size','640x940','--props','\x01Project Settings','--screenshot',output/'ocio-enabled.png'],env,output/'switch.log')
    assert json.loads(mode_comp.read_text())['project']['settings']['color_management']=='OCIO', 'OCIO menu did not activate'
    print('OCIO mode selection and save passed',flush=True)
    for name,space,view in [('aces','ACEScg','ACES 2.0 - SDR 100 nits (Rec.709)'),('native','Linear Rec.709 (sRGB)','Un-tone-mapped')]:
        env=environment(name,'Viewer')
        cpu=output/(name+'-cpu.png');fixture=output/(name+'.weld')
        fixture.write_text(json.dumps({'format':{'width':1024,'height':512},'project':{'color':{'config':'ocio://studio-config-latest','working':space,'display':'sRGB - Display','view':view},'settings':{'color_management':'Nuke' if name=='native' else 'OCIO'}},'nodes':[
            {'name':'Constant1','type':'Constant','params':{'color':[.18,.18,.18,1]}},
            {'name':'Display1','type':'OCIODisplay','inputs':['Constant1'],'params':{'display':'sRGB - Display','view':view}},
            {'name':'Write1','type':'Write','inputs':['Display1'],'params':{'file':str(cpu),'raw':True}},
            {'name':'Viewer1','type':'Viewer','inputs':['Constant1']}]}))
        run([cli,'render',fixture,'-w','Write1','-f','1'],env,output/(name+'-cpu.log'))
        expected=pixels(cpu).most_common(1)[0][0]
        image=output/(name+'-viewer.png')
        env['STRATA_TEST_KEYS']='wait;wait;wait'
        run([exe,fixture,'--view','Constant1','--size','1280x900','--screenshot',image],env,output/(name+'-viewer.log'))
        matched=sum(count for rgb,count in pixels(image).items() if max(abs(a-b) for a,b in zip(rgb,expected))<=2)
        assert matched>20000,(name,expected,matched)
        if name=='aces':assert max(abs(v-118) for v in expected)>5,'ACES reference accidentally matches plain sRGB'
        print(name,'Viewer GPU pixels match CPU display transform',expected,matched,flush=True)

if __name__=='__main__':
    main(*sys.argv[1:])
