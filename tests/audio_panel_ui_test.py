"""Check the integrated comp-audio panel and that its mute setting persists."""
import json, os, subprocess, sys, wave
from pathlib import Path
exe=Path(sys.argv[1]).resolve();out=Path(sys.argv[2]).resolve();out.mkdir(parents=True,exist_ok=True)
track=out/'audio.wav'
with wave.open(str(track),'wb') as audio:
 audio.setnchannels(1);audio.setsampwidth(2);audio.setframerate(48000);audio.writeframes(bytes(96000))
comp=out/'audio.weld';comp.write_text(json.dumps({'format':{'width':16,'height':16},'project':{'audio':{'file':str(track)}},'nodes':[]}))
settings=out/'appdata/Welder/settings.json';settings.parent.mkdir(parents=True,exist_ok=True)
settings.write_text(json.dumps({'mcp_enabled':False,'check_updates':False,'preferences':{'splash_enabled':False,'ui_font':'Verdana','ui_font_size':11}}))
env={k:v for k,v in os.environ.items() if not k.startswith(('STRATA_TEST_','WELDER_TEST_'))}
env.update(APPDATA=str(out/'appdata'),LOCALAPPDATA=str(out/'local'),WELDER_NO_UPDATE_CHECK='1',STRATA_TEST_LOAD_PREFS='1',STRATA_TEST_MAXIMIZE='Properties',STRATA_TEST_PROJECT_TAB='Audio',STRATA_TEST_MOUSE=json.dumps([[20,127,206,True],[21,127,206,False]]),STRATA_TEST_KEYS='wait;key=ctrl+s;wait;wait')
with (out/'audio.log').open('w') as stream:
 subprocess.run([str(exe),str(comp),'--props','\x01Project Settings','--size','640x940','--screenshot',str(out/'audio.png')],env=env,stdout=stream,stderr=subprocess.STDOUT,check=True,timeout=90)
assert json.loads(comp.read_text()).get('project',{}).get('audio',{}).get('mute') is True,'Comp audio mute did not save'
print('PASS: Audio tab mute control persists through Save')
