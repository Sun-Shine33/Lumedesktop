import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsSelect,syncSettingsSelect,settingsReset,settingsGroup} from './settings-frame.js';
import {settingsRange,syncSettingsRange,settingsWidgetSize,syncWidgetSize} from './settings-range.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['acrylic',t('亚克力材质','Acrylic')],['none',t('无材质','No material')]];
// 样式一 is a 400×190 strip by default, 样式二 a 190×190 square by default; either can be resized.
export const momentsStyles=()=>[['1',t('样式一','Style 1')],['2',t('样式二','Style 2')]];
const momentsDefaultWidth=style=>style==='2'?190:400;
export const momentsLimit=60;
export function momentsSummary(p){
  const count=p.items.length;
  if(!count)return t('还没有添加照片或视频','No photos or videos yet');
  const videos=p.items.filter(item=>item.video).length,photos=count-videos;
  return [photos?t(`${photos} 张照片`,`${photos} photo${photos===1?'':'s'}`):'',videos?t(`${videos} 个视频`,`${videos} video${videos===1?'':'s'}`):'']
    .filter(Boolean).join(t('，',', '));
}
export function momentsStatus(state){
  if(state.momentsStatus==='saving')return '';
  if(state.momentsStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.momentsStatus==='unavailable')return t('桌面宿主未连接，时光设置未保存','Desktop host disconnected. Moments settings were not saved.');
  if(state.momentsStatus==='error')return {
    runtime:t('时光组件启动失败，请检查安装文件','Could not start the Moments widget. Check the installation files.'),
    layer:t('无法把时光组件放到桌面层，可能有更高权限的覆盖窗口；请关闭后重试','Could not place the Moments widget on the desktop layer. A higher-privilege overlay may block it; close it and try again.'),
    save:t('时光设置保存失败，已恢复此前设置，请重试','Could not save Moments settings. Previous settings restored. Please try again.'),
    rollback:t('时光组件恢复失败，请重新启用组件','Could not restore the Moments widget. Enable it again.'),
  }[state.momentsError]||t('时光配置读取失败，当前使用默认设置；尚未保存','Could not load Moments settings. Using defaults; not yet saved.');
  if(state.momentsLoadStatus==='recovered')return t('已从备份恢复时光配置，尚未保存到主配置','Moments settings restored from backup; not yet saved to the main configuration.');
  if(state.momentsMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  return '';
}
export function momentsNotice(state,{previousStatus,hasInlineStatus=false}={}){
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.momentsStatus))return momentsStatus(state);
  if(state.momentsStatus==='saved'&&previousStatus==='saving')return t('时光设置已应用并保存','Moments settings applied and saved');
  return null;
}
const button=(action,label,disabled)=>`<button type="button" class="settings-reset-button clock-position-button" data-action="${action}" ${disabled?'disabled':''}><span class="settings-reset-button__label">${h(label)}</span></button>`;
// One row per file: its kind, its name and a button that takes it out.
const list=(p,disabled)=>p.items.map((item,index)=>
  `<div class="setting-row"><label>${h(item.video?t('视频','Video'):t('照片','Photo'))} · ${h(item.name)}</label><div class="clock-position">${button(`moments-remove-${index+1}`,t('移除','Remove'),disabled)}</div></div>`).join('');
const listKey=p=>p.items.map(item=>(item.video?'v:':'p:')+item.name).join('\n');
export function momentsPage(state,tab='settings'){
  const description=t('把自己的照片和视频放在桌面上。','Put your own photos and videos on the desktop.');
  const disabled=state.momentsStatus==='saving',p=state.moments,full=p.items.length>=momentsLimit;
  const defaultWidth=momentsDefaultWidth(p.style||'1');
  const body=tab==='settings'?
    settingsGroup(
      `<div class="setting-row"><label data-moments-summary>${h(momentsSummary(p))}</label><div class="clock-position">${button('moments-add',t('添加照片或视频','Add photos or videos'),disabled||full)}${button('moments-clear',t('全部移除','Remove all'),disabled||!p.items.length)}</div></div>`+
      `<div data-moments-list data-key="${h(listKey(p))}">${list(p,disabled)}</div>`,
      t('内容','Content'))+
    settingsGroup(
      `<div class="setting-row">${settingsRange('moments-interval',t('每张照片停留','Time per photo'),p.interval,3,600,t(' 秒',' s'),disabled,'moments','interval')}</div>`+
      `<div class="setting-row"><label>${t('随机顺序','Shuffle')}</label>${toggle(p.shuffle,t('随机顺序','Shuffle'),'moments-shuffle',disabled)}</div>`,
      t('轮播','Slideshow'))+
    settingsGroup(
      `<div class="setting-row"><label for="moments-style">${t('时光样式','Style')}</label>${settingsSelect('moments-style',t('时光样式','Style'),p.style||'1',momentsStyles(),disabled)}</div>`+
      `<div class="setting-row">${settingsWidgetSize('moments-size',p.width??defaultWidth,defaultWidth,disabled,'moments')}</div>`+
      `<div class="setting-row"><label for="moments-material">${t('材质设置','Material')}</label>${settingsSelect('moments-material',t('材质设置','Material'),p.material,materials(),disabled)}</div>`,
      t('外观','Appearance'))+
    glassSettingsSection('moments')+
    settingsReset('moments-reset',disabled):
    `<div class="settings-details"><h3>${t('功能说明','About this widget')}</h3><p>${h(description)}</p>
      <p>${t('在本页点「添加照片或视频」，或者把文件直接拖到组件上；还没有添加时组件显示一张自带的封面，鼠标移上去中间会出现添加按钮。一个组件最多 60 个文件。文件留在原处，这里只记住位置：移动或删除原文件后，它就显示不出来了。','Choose Add photos or videos on this page, or drop files on the widget; until then the widget shows a cover picture of its own, and an add button appears in its middle under the pointer. A widget holds up to 60 files. The files stay where they are and only their location is remembered: once the original is moved or deleted it can no longer be shown.')}</p>
      <p>${t('画面铺满整个组件，多出的部分裁掉。视频静音循环播放。有多个文件时轮流显示：照片停留设定的秒数，视频播完一遍再换下一个。动图只显示第一帧。','The picture fills the whole widget and the overflow is cut off. Videos play without sound, over and over. With several files they take turns: a photo stays for the set number of seconds, a video plays through once. Animated images show their first frame only.')}</p>
      <p>${t('样式一是长条，样式二是方形，两种都可以再拖动边缘调整大小。组件关闭或被完全遮住时不解码，不占资源。想同时放几组，在组件上右键「新建时光」。','Style 1 is a strip and style 2 a square; either can be resized by its edges. Nothing is decoded while the widget is closed or fully covered. For several sets at once, right-click the widget and choose New Moments.')}</p>
    </div>`;
  return settingsFrame({title:t('时光','Moments'),description,tab,body,status:momentsStatus(state),error:state.momentsStatus==='error',scope:'moments'});
}
export function syncMomentsControls(root,state){
  const disabled=state.momentsStatus==='saving',p=state.moments;
  root.querySelectorAll('[data-action="moments-toggle"]').forEach(control=>{
    control.classList.toggle('checked',p.enabled);control.setAttribute('aria-checked',String(p.enabled));control.disabled=disabled;
  });
  root.querySelectorAll('[data-action="moments-shuffle"]').forEach(control=>{
    control.classList.toggle('checked',p.shuffle);control.setAttribute('aria-checked',String(p.shuffle));control.disabled=disabled;
  });
  const summary=root.querySelector('[data-moments-summary]');if(summary)summary.textContent=momentsSummary(p);
  const add=root.querySelector('[data-action="moments-add"]');if(add)add.disabled=disabled||p.items.length>=momentsLimit;
  const clear=root.querySelector('[data-action="moments-clear"]');if(clear)clear.disabled=disabled||!p.items.length;
  const rows=root.querySelector('[data-moments-list]');
  if(rows){
    // The rows are rebuilt only when the files changed, so a pointer over a button stays over it.
    const key=listKey(p);
    if(rows.dataset.key!==key){rows.innerHTML=list(p,disabled);rows.dataset.key=key;}
    else rows.querySelectorAll('button').forEach(control=>{control.disabled=disabled;});
  }
  syncSettingsRange(root,'moments-interval',p.interval,3,600,t(' 秒',' s'),disabled);
  syncSettingsSelect(root,'moments-style',p.style||'1',momentsStyles(),disabled);
  const defaultWidth=momentsDefaultWidth(p.style||'1');
  syncWidgetSize(root,'moments-size',p.width??defaultWidth,defaultWidth,disabled);
  syncSettingsSelect(root,'moments-material',p.material,materials(),disabled);
  const reset=root.querySelector('[data-action="moments-reset"]');if(reset)reset.disabled=disabled;
  const status=root.querySelector('[data-settings-scope="moments"] .status');
  if(status){status.textContent=momentsStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.momentsStatus==='error'?'alert':'status');status.classList.toggle('error',state.momentsStatus==='error');}
}
