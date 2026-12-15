import {escapeHTML as h,toggle} from './dom.js';
import {settingsFrame,settingsSelect,syncSettingsSelect,settingsReset,settingsColor,syncSettingsColor,settingsGroup} from './settings-frame.js';
import {settingsRange,syncSettingsRange,settingsWidgetSize,syncWidgetSize} from './settings-range.js';
import {glassSettingsSection} from './glass-settings.js';
import {t} from './localization.js';

const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['acrylic',t('亚克力材质','Acrylic')],['none',t('无材质','No material')]];
// 样式一 is a 400×190 strip by default, 样式二 a 190×190 square by default.
export const pomodoroStyles=()=>[['1',t('样式一','Style 1')],['2',t('样式二','Style 2')]];
const pomodoroDefaultWidth=style=>style==='2'?190:400;
const ranges=[['focus',()=>t('专注时长','Focus'),1,120,()=>t(' 分钟',' min')],['shortBreak',()=>t('短休息','Short break'),1,60,()=>t(' 分钟',' min')],
  ['longBreak',()=>t('长休息','Long break'),1,60,()=>t(' 分钟',' min')],['rounds',()=>t('长休息前的专注次数','Focus sessions before a long break'),2,8,()=>t(' 轮',' rounds')]];
const phaseName=phase=>phase==='focus'?t('专注','Focus'):phase==='shortBreak'?t('短休息','Short break'):t('长休息','Long break');
// What the timer is doing now, for the page's status line.
export function pomodoroSummary(p){
  if(!p.enabled||!p.running)return t('开启组件后可以开始计时','Turn the widget on to start the timer');
  const minutes=Math.max(1,Math.ceil((p.remaining??0)/60));
  const state=p.timing?t(`剩余约 ${minutes} 分钟`,`about ${minutes} min left`):t('已暂停','paused');
  return `${phaseName(p.phase)} · ${state} · ${t(`第 ${p.round} / ${p.rounds} 轮`,`round ${p.round} of ${p.rounds}`)} · ${t(`今日 ${p.completed} 个番茄`,`${p.completed} today`)}`;
}
export function pomodoroStatus(state){
  if(state.pomodoroStatus==='saving')return '';
  if(state.pomodoroStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.pomodoroStatus==='unavailable')return t('桌面宿主未连接，番茄钟设置未保存','Desktop host disconnected. Timer settings were not saved.');
  if(state.pomodoroStatus==='error')return {
    runtime:t('番茄钟启动失败，请检查安装文件','Could not start the tomato timer. Check the installation files.'),
    layer:t('无法把番茄钟放到桌面层，可能有更高权限的覆盖窗口；请关闭后重试','Could not place the tomato timer on the desktop layer. A higher-privilege overlay may block it; close it and try again.'),
    save:t('番茄钟设置保存失败，已恢复此前设置，请重试','Could not save timer settings. Previous settings restored. Please try again.'),
    rollback:t('番茄钟恢复失败，请重新启用组件','Could not restore the tomato timer. Enable it again.'),
  }[state.pomodoroError]||t('番茄钟配置读取失败，当前使用默认设置；尚未保存','Could not load timer settings. Using defaults; not yet saved.');
  if(state.pomodoroLoadStatus==='recovered')return t('已从备份恢复番茄钟配置，尚未保存到主配置','Timer settings restored from backup; not yet saved to the main configuration.');
  if(state.pomodoroMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  return '';
}
export function pomodoroNotice(state,{previousStatus,hasInlineStatus=false}={}){
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.pomodoroStatus))return pomodoroStatus(state);
  if(state.pomodoroStatus==='saved'&&previousStatus==='saving')return t('番茄钟设置已应用并保存','Timer settings applied and saved');
  return null;
}
const timerButton=(action,label,disabled)=>`<button type="button" class="settings-reset-button clock-position-button" data-action="${action}" ${disabled?'disabled':''}><span class="settings-reset-button__label">${h(label)}</span></button>`;
const toggleLabel=p=>p.timing?t('暂停','Pause'):t('开始','Start');
export function pomodoroPage(state,tab='settings'){
  const description=t('在桌面用番茄工作法计时：专注一段，休息一段，几轮之后长休息。','A tomato timer on your desktop: focus, take a short break, and a long break after a few rounds.');
  const disabled=state.pomodoroStatus==='saving',p=state.pomodoro,idle=disabled||!p.running;
  const defaultWidth=pomodoroDefaultWidth(p.style||'1');
  const body=tab==='settings'?
    settingsGroup(
      `<div class="setting-row"><label data-pomodoro-summary>${h(pomodoroSummary(p))}</label><div class="clock-position">${timerButton('pomodoro-timer-toggle',toggleLabel(p),idle)}${timerButton('pomodoro-timer-skip',t('跳过这一段','Skip'),idle)}${timerButton('pomodoro-timer-restart',t('全部重置','Reset all'),idle)}</div></div>`,
      t('计时','Timer'))+
    settingsGroup(ranges.map(([key,label,min,max,unit])=>
      `<div class="setting-row">${settingsRange(`pomodoro-${key}`,label(),p[key],min,max,unit(),disabled,'pomodoro',key)}</div>`).join(''),t('时长','Lengths'))+
    settingsGroup(
      `<div class="setting-row"><label>${t('自动开始下一段','Start the next phase automatically')}</label>${toggle(p.autoStart,t('自动开始下一段','Start the next phase automatically'),'pomodoro-autoStart',disabled)}</div>`+
      `<div class="setting-row"><label>${t('结束时播放提示音','Play a sound when a phase ends')}</label>${toggle(p.sound,t('结束时播放提示音','Play a sound when a phase ends'),'pomodoro-sound',disabled)}</div>`,
      t('行为','Behaviour'))+
    settingsGroup(
      `<div class="setting-row"><label for="pomodoro-style">${t('番茄钟样式','Style')}</label>${settingsSelect('pomodoro-style',t('番茄钟样式','Style'),p.style||'1',pomodoroStyles(),disabled)}</div>`+
      `<div class="setting-row">${settingsWidgetSize('pomodoro-size',p.width??defaultWidth,defaultWidth,disabled,'pomodoro')}</div>`+
      settingsColor('pomodoro-color',t('组件颜色','Component color'),p.color,disabled)+
      `<div class="setting-row"><label for="pomodoro-material">${t('材质设置','Material')}</label>${settingsSelect('pomodoro-material',t('材质设置','Material'),p.material,materials(),disabled)}</div>`,
      t('外观','Appearance'))+
    glassSettingsSection('pomodoro')+
    settingsReset('pomodoro-reset',disabled):
    `<div class="settings-details"><h3>${t('功能说明','About this widget')}</h3><p>${h(description)}</p>
      <p>${t('组件上有按钮：开始或暂停、把这一段重新开始。「跳过这一段」和「全部重置」（回到第一轮并清零今天的番茄数）在本页的「计时」里。专注一段结束记一个番茄，跳过的不算。','The widget has buttons to start or pause and to start the phase again. Skip and Reset all (back to the first round, today’s count cleared) are under Timer on this page. A finished focus session counts as one tomato; a skipped one does not.')}</p>
      <p>${t('样式一是长条，样式二是方形；切换形状时窗口会换成对应大小。文字默认白色，可在「组件颜色」中修改。','Style 1 is a strip, style 2 a square; the window takes the matching size when the shape changes. Text is white by default and set with Component color.')}</p>
      <p>${t('计时只在组件显示时进行：关闭组件会暂停。重新启动 Lume 后，正在进行的一段会回到开头并暂停，今天完成的番茄数保留到当天结束。','The timer runs only while the widget is shown: closing it pauses. After Lume restarts, a phase under way goes back to its start, paused; today’s count is kept until the day ends.')}</p>
    </div>`;
  return settingsFrame({title:t('番茄钟','Tomato timer'),description,tab,body,status:pomodoroStatus(state),error:state.pomodoroStatus==='error',scope:'pomodoro'});
}
export function syncPomodoroControls(root,state){
  const disabled=state.pomodoroStatus==='saving',p=state.pomodoro,idle=disabled||!p.running;
  root.querySelectorAll('[data-action="pomodoro-toggle"]').forEach(button=>{
    button.classList.toggle('checked',p.enabled);button.setAttribute('aria-checked',String(p.enabled));button.disabled=disabled;
  });
  for(const [action,value] of [['pomodoro-autoStart',p.autoStart],['pomodoro-sound',p.sound]])
    root.querySelectorAll(`[data-action="${action}"]`).forEach(button=>{
      button.classList.toggle('checked',value);button.setAttribute('aria-checked',String(value));button.disabled=disabled;
    });
  const summary=root.querySelector('[data-pomodoro-summary]');if(summary)summary.textContent=pomodoroSummary(p);
  for(const action of ['pomodoro-timer-toggle','pomodoro-timer-skip','pomodoro-timer-restart']){
    const button=root.querySelector(`[data-action="${action}"]`);if(!button)continue;
    button.disabled=idle;
    if(action==='pomodoro-timer-toggle'){const label=button.querySelector('span');if(label)label.textContent=toggleLabel(p);}
  }
  for(const [key,,min,max,unit] of ranges)syncSettingsRange(root,`pomodoro-${key}`,p[key],min,max,unit(),disabled);
  syncSettingsSelect(root,'pomodoro-style',p.style||'1',pomodoroStyles(),disabled);
  const defaultWidth=pomodoroDefaultWidth(p.style||'1');
  syncWidgetSize(root,'pomodoro-size',p.width??defaultWidth,defaultWidth,disabled);
  syncSettingsSelect(root,'pomodoro-material',p.material,materials(),disabled);
  syncSettingsColor(root,'pomodoro-color',p.color,disabled);
  const reset=root.querySelector('[data-action="pomodoro-reset"]');if(reset)reset.disabled=disabled;
  const status=root.querySelector('[data-settings-scope="pomodoro"] .status');
  if(status){status.textContent=pomodoroStatus(state);status.hidden=!status.textContent;
    status.setAttribute('role',state.pomodoroStatus==='error'?'alert':'status');status.classList.toggle('error',state.pomodoroStatus==='error');}
}
