"""Opt-in Windows/OpenGL integration check for live Preferences bindings.
Run: python tests/preferences_ui_test.py path/to/welder_ui.exe output-directory
Uses isolated settings and the editor's screenshot/input harness, never artist settings.
"""
import collections
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zlib


def pixels(path, region=None):
    data = Path(path).read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    pos, compressed = 8, bytearray()
    while pos < len(data):
        length = struct.unpack_from('>I', data, pos)[0]
        kind, payload = data[pos+4:pos+8], data[pos+8:pos+8+length]
        if kind == b'IHDR':
            width, height, depth, color, *_ = struct.unpack('>IIBBBBB', payload)
            assert depth == 8 and color in (2, 6), (depth, color)
        if kind == b'IDAT':
            compressed.extend(payload)
        pos += length + 12
    channels = 3 if color == 2 else 4
    stride = width * channels
    raw, previous, counts = zlib.decompress(compressed), bytearray(stride), collections.Counter()
    def paeth(a, b, c):
        p = a+b-c
        distances = (abs(p-a), abs(p-b), abs(p-c))
        return (a, b, c)[distances.index(min(distances))]
    for y in range(height):
        at = y * (stride+1)
        mode, row = raw[at], bytearray(raw[at+1:at+1+stride])
        for x in range(stride) if mode else ():
            left = row[x-channels] if x >= channels else 0
            up = previous[x]
            corner = previous[x-channels] if x >= channels else 0
            predictor = left if mode==1 else up if mode==2 else (left+up)//2 if mode==3 else paeth(left,up,corner)
            row[x] = (row[x]+predictor) & 255
        if region is None or region[1]<=y<region[3]:
            left,right=(0,width) if region is None else (region[0],region[2])
            counts.update(tuple(row[x:x+3]) for x in range(left*channels,right*channels,channels))
        previous = row
    return counts


def color(rgb):
    return [v/255 for v in rgb]+[1.0]


def main(executable, output):
    executable, output = Path(executable).resolve(), Path(output).resolve()
    output.mkdir(parents=True, exist_ok=True)
    comp = output/'preferences.weld'
    comp.write_text(json.dumps({'format': {'width': 16, 'height': 16}, 'frame_range': [1, 10],
        'nodes': [
            {'name': 'Constant1', 'type': 'Constant', 'ui': {'x':0,'y':0}},
            {'name': 'Grade1', 'type': 'Grade', 'inputs':['Constant1'], 'params':{'gain':{'keys':[[1,.2],[10,.8]]}}, 'ui':{'x':0,'y':140}},
            {'name': 'Blur1', 'type': 'Blur', 'inputs':['Grade1'], 'params':{'size':{'expr':'Grade1.gain'}}, 'ui':{'x':230,'y':140}},
            {'name': 'Viewer1', 'type': 'Viewer', 'inputs':['Blur1'], 'ui':{'x':230,'y':280}}]}))
    common = {'mcp_enabled':False, 'check_updates':False, 'splash_enabled':False, 'node_shade':False,
        'graph_color':color((18,41,67)), 'node_other':color((32,210,155)),
        'node_colors':[{'match':'blur','color':color((170,30,200))}],
        'node_selected':color((230,51,40)), 'node_input_selected':color((0,255,125)),
        'arrow_down':color((20,220,250)), 'output_arrow_length':0.0,
        'curve_background':color((9,29,59)), 'curve_current':color((255,110,10)),
        'curve_unselected':color((239,40,130)), 'curve_selected':color((80,250,30)),
        'animated_color':color((240,160,40)), 'ui_background':color((39,28,53)), 'ui_base':color((24,35,46)), 'ui_button':color((66,45,84))}
    def capture(name, panel, changes=None, extra=None, nodes=None):
        folder = output/name
        settings = folder/'appdata'/'Welder'/'settings.json' if os.name=='nt' else folder/'home'/'.config'/'welder'/'settings.json'
        settings.parent.mkdir(parents=True, exist_ok=True)
        prefs = dict(common, **(changes or {}))
        settings.write_text(json.dumps({'preferences':prefs, 'mcp_enabled':False, 'check_updates':False}))
        inherited={k:v for k,v in os.environ.items() if not k.startswith(("STRATA_TEST_","WELDER_TEST_"))}
        env = dict(inherited, APPDATA=str(folder/'appdata'), LOCALAPPDATA=str(folder/'local'), HOME=str(folder/'home'),
                   STRATA_TEST_LOAD_PREFS='1', STRATA_TEST_MAXIMIZE=panel, WELDER_NO_UPDATE_CHECK='1')
        for key in ('STRATA_TEST_KEYS','STRATA_TEST_PREFS','STRATA_TEST_MOUSE'):
            env.pop(key, None)
        env.update(extra or {})
        case_comp=comp
        if nodes:
            contents=json.loads(comp.read_text()); contents['nodes'].extend(nodes)
            case_comp=folder/'case.weld'; case_comp.write_text(json.dumps(contents))
        image = output/(name+'.png')
        with (output/(name+'.log')).open('w') as log:
            subprocess.run([str(executable),str(case_comp),'--size','1280x900','--select','Grade1','--props','Grade1','--frame','5',
                            '--screenshot',str(image)],env=env,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=90)
        return pixels(image), settings
    graph,_ = capture('graph','Node Graph')
    assert graph[(18,41,67)]>50000, 'graph background preference not drawn'
    assert graph[(170,30,200)]>100, 'case-insensitive node type color not applied'
    assert graph[(32,210,155)]>100, 'All Others color not applied'
    assert graph[(230,51,40)]>100, 'selected node color not applied'
    assert graph[(0,255,125)]>5, 'selected input color not applied'
    long,_ = capture('output-arrow','Node Graph',{'output_arrow_length':30.0})
    assert long[(20,220,250)]>graph[(20,220,250)]+30, 'output arrow length does not affect geometry'
    expression,_ = capture('expression-connectors','Node Graph',{'expression_arrow':color((185,144,245))})
    hidden,_ = capture('expression-hidden','Node Graph',{'expression_arrow':color((185,144,245)),'expression_arrows':False})
    assert expression[(185,144,245)]>5 and hidden[(185,144,245)]==0, 'expression visibility or color is ignored'
    bbox,_ = capture('bounding-box','Node Graph',{'bbox_warning':True,'bbox_threshold':10.,'bbox_highlight':color((250,10,180))},extra={'STRATA_TEST_KEYS':'wait;wait;wait'},nodes=[
        {'name':'Transform1','type':'Transform','inputs':['Constant1'],'params':{'scale':4,'center':[8,8]},'ui':{'x':460,'y':140}}])
    assert bbox[(250,10,180)]>20, 'oversized bounding box does not show the configured warning'
    deep,_ = capture('deep-connectors','Node Graph',{'deep_arrow':color((200,60,210))},nodes=[
        {'name':'DeepFromImage1','type':'DeepFromImage','inputs':['Constant1'],'ui':{'x':460,'y':0}},
        {'name':'DeepToImage1','type':'DeepToImage','inputs':['DeepFromImage1'],'ui':{'x':460,'y':140}}])
    assert deep[(200,60,210)]>5, 'deep connector ignores its color'
    linked_nodes=[{'name':'Keyer1','type':'Keyer','ui':{'x':460,'y':0}},
                  {'name':'Keyer2','type':'Keyer','params':{'input_link':'Keyer1'},'ui':{'x':460,'y':140}}]
    linked,_ = capture('linked-connectors','Node Graph',{'link_arrow':color((20,160,240))},nodes=linked_nodes)
    hidden,_ = capture('linked-hidden','Node Graph',{'link_arrow':color((20,160,240)),'link_arrows':False},nodes=linked_nodes)
    assert linked[(20,160,240)]>5 and hidden[(20,160,240)]==0, 'linked-knob arrow visibility or color is ignored'
    curves,_ = capture('curves','Curve Editor')
    assert curves[(9,29,59)]>10000 and curves[(255,110,10)]>20 and curves[(239,40,130)]>5, 'curve drawing ignores preferences'
    dope,_ = capture('dope','Dope Sheet')
    assert dope[(9,29,59)]>10000 and sum(n for rgb,n in dope.items() if rgb[0]>180 and 80<rgb[1]<135 and rgb[2]<40)>50 and dope[(239,40,130)]>5, 'Dope Sheet drawing ignores preferences'
    appearance,_ = capture('appearance','Properties')
    assert appearance[(24,35,46)]>100, 'node value fields ignore Base color'
    assert appearance[(240,160,40)]>50, 'animated value field ignores Animated color'
    font,_ = capture('font','Properties',{'ui_font':'Courier New','ui_font_bold':True})
    a=pixels(output/'appearance.png',(30,115,1240,520)); b=pixels(output/'font.png',(30,115,1240,520))
    assert sum(abs(a[k]-b[k]) for k in a.keys()|b.keys())>1000, 'node panel font preference has no visible effect'
    cancel,settings = capture('cancel','Node Graph',extra={'STRATA_TEST_PREFS':'General','STRATA_TEST_MAXIMIZE':'',
        'STRATA_TEST_KEYS':'wait;wait;wait', 'STRATA_TEST_MOUSE':json.dumps([[15,158,847,False],[16,158,847,True],[18,158,847,False],[30,1132,847,False],[31,1132,847,True],[33,1132,847,False]])})
    assert cancel[(18,41,67)]>50000, 'Cancel applied draft settings'
    assert json.loads(settings.read_text())['preferences']['graph_color']==common['graph_color'], 'Cancel persisted draft'
    restored,settings = capture('restore','Node Graph',extra={'STRATA_TEST_PREFS':'General','STRATA_TEST_MAXIMIZE':'',
        'STRATA_TEST_KEYS':'wait;wait;wait', 'STRATA_TEST_MOUSE':json.dumps([[15,158,847,False],[16,158,847,True],[18,158,847,False],[30,1046,847,False],[31,1046,847,True],[33,1046,847,False]])})
    assert restored[(50,50,50)]>50000, 'OK did not apply restored graph color'
    assert json.loads(settings.read_text())['preferences']['graph_color']!=common['graph_color'], 'OK did not persist settings'
    print('PASS: live graph, arrow geometry, expression/deep/link colors and visibility, bbox warnings, node colors, curve/dope colors, panel font, OK/Cancel and persistence')


if __name__ == '__main__':
    main(*sys.argv[1:])
