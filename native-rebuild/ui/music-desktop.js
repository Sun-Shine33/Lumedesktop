import {settingsFrame,settingsSelect,syncSettingsControlBusy,syncSettingsSelect} from './settings-frame.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

export const musicDesktopMaterials=()=>[
  ['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['acrylic',t('亚克力材质','Acrylic')],
];
const desktopTitle=()=>t('桌面音乐','Desktop music');
const desktopDescription=()=>t('在桌面显示 Windows 正在播放的媒体，支持播放、暂停与切歌。',
  'Show media playing in Windows and control playback from the desktop.');
const desktopStatus=controls=>controls.error?t('桌面音乐组件操作失败，请重试','Could not update the desktop music widget.'):
  !controls.pending&&controls.enabled&&!controls.running?t('桌面音乐组件未运行','The desktop music widget is not running.'): '';
export function musicDesktopPage(controls={pending:true},tab='settings') {
  const body=`<div class="setting-row"><label for="music-desktop-enabled">${t('启用组件','Enable widget')}</label>
    <button id="music-desktop-enabled" type="button" role="switch" aria-label="${desktopTitle()}" aria-checked="${!!controls.enabled}"
      class="switch${controls.enabled?' checked':''}" data-music-action="desktop-enabled" ${controls.pending?'disabled':''}><span></span></button></div>
    <div class="setting-row"><label for="music-desktop-material">${t('材质','Material')}</label>
      ${settingsSelect('music-desktop-material',t('材质','Material'),controls.material||'liquid-glass',musicDesktopMaterials(),!!controls.pending)}</div>
    ${glassSettingsSection('music')}`;
  return `<section class="MusicDesktopSettings" data-music-root data-screen="desktop">${settingsFrame({
    title:desktopTitle(),description:desktopDescription(),tab,
    body:tab==='settings'?body:`<div class="settings-details"><p>${desktopDescription()}</p></div>`,
    status:desktopStatus(controls),error:!!controls.error,scope:'music-desktop',
  })}</section>`;
}

export function syncMusicDesktopSettings(root,controls) {
  const settings=root.querySelector('[data-settings-scope="music-desktop"]');
  if(!settings)return;
  const enabled=settings.querySelector('#music-desktop-enabled');
  if(enabled) {
    enabled.classList.toggle('checked',!!controls.enabled);
    enabled.setAttribute('aria-checked',String(!!controls.enabled));
    syncSettingsControlBusy(enabled,!!controls.pending);
  }
  syncSettingsSelect(settings,'music-desktop-material',controls.material||'liquid-glass',
    musicDesktopMaterials(),!!controls.pending);
  const status=settings.querySelector('.settings-card > .status');
  if(status) {
    status.textContent=desktopStatus(controls);
    status.hidden=!status.textContent;
    status.classList.toggle('error',!!controls.error);
    status.setAttribute('role',controls.error?'alert':'status');
  }
}

const exact=(value,keys)=>value && typeof value==='object' && !Array.isArray(value) &&
  Object.keys(value).length===keys.length&&keys.every(key=>Object.hasOwn(value,key));
const materials=['liquid-glass','frosted-glass','acrylic'];
export function validMusicDesktopCommand(action,fields) {
  return action==='snapshot'&&exact(fields,[]) ||
    action==='setEnabled'&&exact(fields,['value'])&&typeof fields.value==='boolean' ||
    action==='setMaterial'&&exact(fields,['value'])&&materials.includes(fields.value);
}
export function validMusicDesktopMessage(message) {
  return exact(message,['version','type','enabled','running','stopped','locked','material','width','height',
    'loadStatus','error','smtc','result','saved'])&&message.version===1&&message.type==='music-desktop-state'&&
    ['enabled','running','stopped','locked','saved'].every(key=>typeof message[key]==='boolean')&&
    materials.includes(message.material)&&
    Number.isInteger(message.width)&&message.width>=320&&message.width<=720&&
    Number.isInteger(message.height)&&message.height>=152&&message.height<=720&&
    ['not-restored','fresh','loaded','recovered','failed'].includes(message.loadStatus)&&
    ['','path','load','runtime','rollback','save','smtc','settings','not-restored'].includes(message.error)&&
    exact(message.smtc,['registered','status'])&&typeof message.smtc.registered==='boolean'&&
    ['stopped','not-restored','verification','failed','ready','inactive'].includes(message.smtc.status)&&
    ['snapshot','applied'].includes(message.result);
}
export function createMusicDesktop({send,onChange,onError}={}) {
  let state={enabled:false,running:false,error:'',pending:false},disposed=false;
  const emit=()=>onChange?.({...state});
  function post(action,fields={}) {
    if(disposed||!validMusicDesktopCommand(action,fields))return false;
    if(action!=='snapshot'&&state.pending)return false;
    state={...state,pending:action!=='snapshot'};emit();
    try {if(send?.(action,fields)===true)return true;}catch{}
    state={...state,pending:false,error:'unavailable'};emit();onError?.(state.error);return false;
  }
  return {
    get state(){return {...state};},
    load:()=>post('snapshot'),
    setEnabled:value=>post('setEnabled',{value}),
    setMaterial:value=>post('setMaterial',{value}),
    receive(message) {
      if(disposed||!validMusicDesktopMessage(message))return false;
      state={...message,pending:false};emit();
      if(message.error)onError?.(message.error);
      return true;
    },
    dispose(){disposed=true;},
  };
}
