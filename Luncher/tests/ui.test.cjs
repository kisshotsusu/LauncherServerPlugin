// node tests/ui.test.cjs
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
function element() {
  const classes = new Set();
  return {textContent:'',value:'',disabled:false,children:[],events:{},
    classList:{add:x=>classes.add(x),remove:x=>classes.delete(x),contains:x=>classes.has(x),toggle(x,on){if(on===undefined)on=!classes.has(x);on?classes.add(x):classes.delete(x);}},
    style:{setProperty(){},removeProperty(){}},setAttribute(){},focus(){},
    open:false,showModal(){this.open=true;},close(){this.open=false;},
    addEventListener(type,fn){this.events[type]=fn;},querySelectorAll(){return [];},
    append(...items){this.children.push(...items);},appendChild(item){this.children.push(item);},replaceChildren(){this.children=[];},
    getContext(){return {};}};
}
const nodes = new Map();
const get = id => {if(!nodes.has(id))nodes.set(id,element());return nodes.get(id);};
const messages = [], resizeListeners = new Set();
let now=1000;
const context = vm.createContext({URL,console,location:{search:''},innerWidth:1280,innerHeight:760,
  performance:{now:()=>now},setTimeout:()=>1,clearInterval(){},cancelAnimationFrame(){},requestAnimationFrame:()=>1,
  window:{chrome:{webview:{postMessage:m=>messages.push(m),addEventListener(){}}},
    addEventListener:(type,fn)=>resizeListeners.add(fn),removeEventListener:(type,fn)=>resizeListeners.delete(fn)},
  document:{getElementById:get,createElement:element,addEventListener(){},querySelectorAll:()=>['btnRefresh','btnRepairMenu','btnSettingsSave','btnBrowse'].map(get)}});
get('gameTitle').textContent = '星穹云启';
vm.runInContext(fs.readFileSync(path.join(__dirname,'../ui/app.js'),'utf8'),context);
context.applyInit({gameTitle:'避难所 · 夏日更新'});
assert.equal(get('gameTitle').textContent, '避难所 · 夏日更新');
context.handleHost({type:'game_title',gameTitle:'<b>更新</b>'});
assert.equal(get('gameTitle').textContent, '<b>更新</b>');
context.handleHost({type:'game_title',gameTitle:''});
assert.equal(get('gameTitle').textContent, '星穹云启');
context.handleHost({type:'announcement',announcement:{title:'维护通知',body:'今晚维护\n<保留原文>'}});
assert.equal(get('announcement').hidden, false);
assert.equal(get('announcementBody').textContent, '今晚维护\n<保留原文>');
context.handleHost({type:'announcement',announcement:null});
assert.equal(get('announcement').hidden, true);
context.applyInit({frames:[],busy:false,installed:true,serverUrl:'http://localhost',lastResult:'失败',lastResultOk:false});
assert.equal(get('operationStatus').textContent,'失败');
assert.equal(get('operationStatus').classList.contains('error'),true);
context.setupFrames([],12); context.setupFrames([],12);
assert.equal(resizeListeners.size,1,'frame refresh must not accumulate resize handlers');
context.renderPending([{type:'resource',versionId:'<script>',totalSize:1024}], '');
assert.equal(get('updateList').children[0].textContent,'资源基础包 <script> · 1.0 KB');
context.renderBusy(true,2);
assert.equal(get('btnRefresh').disabled,true);
assert.equal(get('btnSettingsSave').disabled,true);
assert.equal(get('btnLaunch').disabled,false,'launch button must stay operable to pause/resume during download');
assert.equal(get('btnPause').classList.contains('hidden'),false);
assert.equal(get('btnPause').textContent,'暂停');
get('btnLaunch').events.click();
assert.equal(messages.at(-1).type,'pause');
context.handleHost({type:'paused',paused:true});
assert.equal(get('btnPause').textContent,'继续');
get('btnLaunch').events.click();
assert.equal(messages.at(-1).type,'resume');
context.handleHost({type:'paused',paused:false});
get('btnPause').events.click();
assert.equal(messages.at(-1).type,'pause');
context.handleHost({type:'paused',paused:true});
get('btnPause').events.click();
assert.equal(messages.at(-1).type,'resume');
context.handleHost({type:'paused',paused:false});
assert.equal(get('btnPause').textContent,'暂停');
context.renderProgress(true,0.2,'game.pak',10240,true,2);
now+=1000;context.renderProgress(true,0.4,'game.pak',10240,true,2);
assert.match(get('transferInfo').textContent,/4.0 KB \/ 10.0 KB.*预计剩余/);
get('btnCancel').events.click();
assert.equal(get('btnCancel').disabled,true);
assert.equal(messages.at(-1).type,'cancel');
context.renderBusy(false,0);
assert.equal(get('btnSettingsSave').disabled,false);
context.applyInit({frames:[],launcherVersion:'0.0.005',gamePath:'saved',serverUrl:'http://localhost'});
assert.equal(get('settingsLauncherVersion').textContent,'0.0.005');
context.openSettings();
assert.equal(get('settingsPanel').open,true);
assert.equal(get('settingsGeneralPanel').hidden,false);
get('settingsDownloadTab').events.click();
assert.equal(get('settingsGeneralPanel').hidden,true);
assert.equal(get('settingsDownloadPanel').hidden,false);
get('setGamePath').value='draft';
get('settingsDownloadTab').events.keydown({key:'ArrowDown',preventDefault(){}});
assert.equal(get('settingsBackgroundPanel').hidden,false);
get('settingsAboutTab').events.click();
assert.equal(get('settingsAboutPanel').hidden,false);
assert.equal(get('settingsBackgroundPanel').hidden,true);
assert.equal(get('setGamePath').value,'draft','switching settings tabs preserves the draft');
context.applyInit({frames:[],gamePath:'saved',serverUrl:'http://localhost'});
assert.equal(get('setGamePath').value,'draft','background snapshots preserve settings draft');
const count=messages.length;
context.handleHost({type:'folder_selected',path:'new-folder'});
assert.equal(messages.length,count,'browse in settings must not save immediately');
assert.equal(get('setGamePath').value,'new-folder');
get('setServerUrl').value='file:///invalid';
get('settingsForm').events.submit({preventDefault(){}});
assert.equal(messages.length,count,'invalid server URL must not be sent');
assert.equal(get('settingsGeneralPanel').hidden,false,'invalid input returns to its tab');
assert.match(get('settingsMessage').textContent,/服务器地址/);
context.handleHost({type:'settings_saved',ok:false,message:'busy'});
assert.equal(get('settingsPanel').open,true);
assert.equal(get('settingsMessage').textContent,'busy');
context.handleHost({type:'settings_saved'});
assert.equal(get('settingsPanel').open,false);
context.openSettings();
get('settingsPanel').events.cancel({preventDefault(){}});
assert.equal(get('settingsPanel').open,false,'Escape closes the settings dialog');
console.log('Launcher UI tests passed: progress, update details, errors, busy guards, settings drafts and background lifecycle.');
