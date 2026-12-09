"""Validate a user-supplied OCIO config folder without copying it into the repository.
Usage: python tests/ocio_config_library_test.py editor.exe config-folder output-folder
"""
import json
import os
from pathlib import Path
import subprocess
import sys
from preferences_ui_test import pixels


def main(exe, root, output):
    exe=Path(exe).resolve();root=Path(root).resolve();output=Path(output).resolve();output.mkdir(parents=True,exist_ok=True)
    configs=sorted(root.glob('*.ocio'))+sorted(root.glob('*/config.ocio'))
    assert configs,'No configs found'
    def env_for(name, panel):
        folder=output/name;file=folder/'appdata'/'Welder'/'settings.json';file.parent.mkdir(parents=True,exist_ok=True)
        file.write_text(json.dumps({'mcp_enabled':False,'check_updates':False,'preferences':{'splash_enabled':False,'ui_font':'Verdana','ui_font_size':11,'ocio_config_paths':[str(root)]}}))
        env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
        env.update(APPDATA=str(folder/'appdata'),LOCALAPPDATA=str(folder/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE=panel)
        return env
    def run(command,env,log):
        with log.open('w') as stream:subprocess.run([str(a) for a in command],env=env,stdout=stream,stderr=subprocess.STDOUT,check=True,timeout=120)
    fixture=None
    for config in configs:
        name=config.parent.name if config.stem=='config' else config.stem
        cpu=output/(name+'-cpu.png');gamma=output/(name+'-gamma.png');file=output/(name+'.weld')
        data={'format':{'width':1024,'height':512},'project':{'color':{'config':str(config),'working':'scene_linear','integer':'matte_paint','display':'','view':''},'settings':{'color_management':'OCIO','thumbnail_space':'color_picking','integer16_space':'texture_paint','log_space':'compositing_log','float_space':'scene_linear'}},'nodes':[
            {'name':'Constant1','type':'Constant','params':{'color':[.18,.18,.18,1]}},
            {'name':'Display1','type':'OCIODisplay','inputs':['Constant1']},
            {'name':'Write1','type':'Write','inputs':['Display1'],'params':{'file':str(cpu),'raw':True}},
            {'name':'Viewer1','type':'Viewer','inputs':['Constant1']},
            {'name':'GammaInput','type':'Constant','params':{'color':[.5,.5,.5,1]}},
            {'name':'GammaDecode','type':'OCIOColorSpace','inputs':['GammaInput'],'params':{'in_colorspace':'Gamma2.2','out_colorspace':'working'}},
            {'name':'WriteGamma','type':'Write','inputs':['GammaDecode'],'params':{'file':str(gamma),'raw':True}}]}
        file.write_text(json.dumps(data));env=env_for(name,'Viewer')
        run([exe.with_name('welder.exe'),'render',file,'-w','Write1,WriteGamma','-f','1'],env,output/(name+'-cpu.log'))
        decoded=pixels(gamma).most_common(1)[0][0];assert max(abs(v-55) for v in decoded)<=1,(name,decoded)
        expected=pixels(cpu).most_common(1)[0][0];image=output/(name+'-viewer.png')
        env['STRATA_TEST_KEYS']='wait;wait;wait'
        run([exe,file,'--view','Constant1','--size','1280x900','--screenshot',image],env,output/(name+'-viewer.log'))
        matching=sum(count for rgb,count in pixels(image).items() if max(abs(a-b) for a,b in zip(rgb,expected))<=3)
        assert matching>20000,(name,expected,matching)
        print(name,'CPU and Viewer/LUT validation passed',expected,matching,flush=True)
        if name=='aces_1.2':fixture=file
    if fixture:
        env=env_for('menu','Properties');env.update(STRATA_TEST_PROJECT_TAB='Color',STRATA_TEST_KEYS='wait;wait;wait;wait',STRATA_TEST_MOUSE=json.dumps([[20,300,176,True],[21,300,176,False],[40,180,204,False]]))
        run([exe,fixture,'--size','640x940','--props','\x01Project Settings','--screenshot',output/'config-menu.png'],env,output/'config-menu.log')
        env=env_for('panel','Properties');env['STRATA_TEST_PROJECT_TAB']='Color'
        run([exe,fixture,'--size','640x940','--props','\x01Project Settings','--screenshot',output/'aces-project-settings.png'],env,output/'aces-project-settings.log')
    print('Supplied config library passed',len(configs),'configs',flush=True)

if __name__=='__main__':main(*sys.argv[1:])
