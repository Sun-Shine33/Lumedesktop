import {settingsFrame,settingsSelect,settingsGroup,syncSettingsSelect,settingsReset,syncSettingsControlBusy} from './settings-frame.js';
import {glassSettingsSection} from './glass-settings.js';
import {escapeHTML,toggle} from './dom.js';
import {t} from './localization.js';
import {organizerDisplayedEnabled} from './state.js';
import {settingsRange,syncSettingsRange} from './settings-range.js';
const materials=()=>[['liquid-glass',t('液态玻璃','Liquid glass')],['frosted-glass',t('磨砂玻璃','Frosted glass')],['acrylic',t('亚克力材质','Acrylic')],['none',t('无材质','No material')]];
export function organizerStatus(state){
  if(state.organizerStatus==='saving')return typeof state.organizerPending==='boolean'
    ? state.organizerPending?t('正在开启...','Starting...'):t('正在关闭...','Stopping...')
    : '';
  if(state.organizerStatus==='loading')return t('正在读取设置...','Loading settings...');
  if(state.organizerStatus==='unavailable')return t('桌面宿主未连接，图标收纳设置未保存','Desktop host disconnected. Icon organizer settings were not saved.');
  if(state.organizerStatus==='error')return {
    runtime:t('图标收纳启动失败，请检查安装文件','Could not start the icon organizer. Check the installation files.'),save:t('图标收纳设置保存失败，已恢复此前设置，请重试','Could not save icon organizer settings. Previous settings restored. Please try again.'),
    rollback:t('图标收纳恢复失败，请重新启用组件','Could not restore the icon organizer. Enable the widget again.'),editor:t('收纳标题编辑器启动失败，请重试','Could not open the organizer title editor. Please try again.'),
    open:t('无法打开收纳项目，请检查默认应用和访问权限','Could not open the item. Check the default app and access permissions.'),invalid:t('收纳项目无效，请选择有效的本地文件或文件夹','Invalid item. Select a valid local file or folder.'),
    recycle:t('部分图标未移入回收站，已保留在收纳中','Some icons could not be recycled and remain in the collection.'),
    target:t('收纳项目不存在或无法访问，请检查原文件','The item is missing or inaccessible. Check the original file.'),limit:t('收纳框数量已达上限，请合并或关闭空收纳框后重试','The collection limit has been reached. Merge collections or close empty collections and try again.'),
  }[state.organizerError]||t('图标收纳配置读取失败，当前使用默认设置；尚未保存','Could not load icon organizer settings. Using defaults; not yet saved.');
  if(state.organizerLoadStatus==='recovered')return t('已从备份恢复图标收纳配置，尚未保存到主配置','Icon organizer settings restored from backup; not yet saved to the main configuration.');
  if(state.organizerMaterialStatus==='transparent-fallback')return t('当前使用兼容材质','Using a compatible material.');
  return '';
}
export function organizerNotice(state,{previousStatus,hasInlineStatus=false}={}){
  if(hasInlineStatus)return null;
  if(['error','unavailable','recovered'].includes(state.organizerStatus))return organizerStatus(state);
  if(state.organizerStatus==='saved'&&previousStatus==='saving')return !state.organizer.enabled&&!state.organizer.running
    ?t('图标收纳已关闭','Icon organizer closed')
    :t('图标收纳设置已应用并保存','Icon organizer settings applied and saved');
  return null;
}
export function organizerPage(state,tab='settings'){
  const description=t('在桌面集中收纳快捷方式、文件与文件夹。','Organize shortcuts, files and folders on your desktop.');
  const disabled=state.organizerStatus==='saving',p=state.organizer;
  const body=tab==='settings'?
    settingsGroup(`<div class="setting-row organizer-title-row">
      <button type="button" id="organizer-title" class="organizer-collection-name" data-organizer-title
        title="${escapeHTML(t('双击或按 F2 编辑名称','Double-click or press F2 to edit the name'))}"
        ${!canEditTitle(state)?'disabled':''}>${escapeHTML(p.title)}</button>
      <input type="text" class="organizer-title-input" data-organizer-title-input
        aria-label="${escapeHTML(t('收纳名称','Collection name'))}" maxlength="160" hidden>
    </div>`,t('名称','Name'))+
    settingsGroup(`<div class="setting-row"><label for="organizer-material">${t('材质设置','Material')}</label>${settingsSelect('organizer-material',t('材质设置','Material'),p.material,materials(),disabled)}</div>`,t('材质','Material'))+
    glassSettingsSection('organizer')+
    settingsGroup(
    `<div class="setting-row">${settingsRange('organizer-icon-scale',t('图标大小','Icon size'),p.iconScale??70,50,120,'%',disabled,'organizer','iconScale')}</div>`+
    `<div class="setting-row">${settingsRange('organizer-icon-spacing',t('图标间距','Icon spacing'),p.iconSpacing??8,0,24,' px',disabled,'organizer','iconSpacing')}</div>`+
    `<div class="setting-row"><label>${t('图标名称','Icon names')}</label>${toggle(p.showNames??true,t('图标名称','Icon names'),'organizer-show-names',disabled)}</div>`,t('图标','Icons'))+
    settingsGroup(
    `<div class="setting-row"><label>${t('自动收纳新图标','Collect new icons')}</label>${toggle(p.collectNew??true,t('自动收纳新图标','Collect new icons'),'organizer-collect-new',disabled)}</div>`,t('自动收纳','Automatic collection'))+
    settingsReset('organizer-reset',disabled,{currentStyle:true}):
    `<div class="settings-details"><h3>${t('功能说明','About this widget')}</h3>
      <p>${t('默认有「桌面」「文件」和「新增」三个标签，图标大小为 70%。个人桌面和公共桌面上的应用及其快捷方式会自动同步到「桌面」，其他项目会同步到「文件」。开启「自动收纳新图标」后，桌面上新出现的项目会自动收集到「新增」；关闭后不再自动收集到「新增」。','The organizer starts with Desktop, Files and New tabs and 70% icon size. Apps and app shortcuts from your personal and public desktops sync to Desktop. Other items sync to Files. When Collect new icons is enabled, new desktop items are collected in New. When it is disabled, new items are no longer collected there.')}</p>
      <p>${t('可将文件或文件夹拖入收纳，拖动图标排序，双击打开。右键收纳空白处，选择「显示方式」可切换折叠或展开，也可选择列表或图标布局。两项选择分别保存。','Drag files or folders into the organizer, drag icons to reorder them, and double-click to open. Right-click an empty area and choose Display to collapse or expand the organizer or switch between list and icon layouts. Each choice is saved separately.')}</p>
      <p>${t('右键图标打开 Windows 文件菜单。选中图标后按 Delete 键可将它移出收纳，保留原文件。','Right-click an icon to open the Windows file menu. Select an icon and press Delete to remove it from the organizer while keeping the original file.')}</p>
      <p>${t('整理好之后桌面上新出现的文件、文件夹和快捷方式，会放进一个名为「新增」的收纳。把图标移到别的收纳或移除后，不会再次出现。','Files, folders and shortcuts that appear on the desktop after it was organized go into a collection named 新增. An icon you move to another collection or remove does not come back.')}</p>
    </div>`;
  return settingsFrame({title:t('图标收纳','Icon organizer'),description,tab,body,status:organizerStatus(state),error:state.organizerStatus==='error',scope:'organizer'});
}
const titleEdits=new WeakMap();
const canEditTitle=state=>!['loading','saving','unavailable'].includes(state.organizerStatus) && !!state.organizer.selectedCollectionId;

function closeTitleEditor(input,restoreFocus=false) {
  titleEdits.delete(input);
  const label=input.previousElementSibling;
  label.hidden=false;
  input.hidden=true;
  if(restoreFocus)label.focus();
}

export function mountOrganizerTitleEditor(root,{getState,save}) {
  const begin=label=>{
    const state=getState();
    if(!canEditTitle(state)||label.hidden)return;
    const input=label.nextElementSibling;
    const {selectedCollectionId,title}=state.organizer;
    titleEdits.set(input,{selectedCollectionId,title});
    input.value=title;
    input.setCustomValidity('');
    input.hidden=false;
    label.hidden=true;
    input.focus();
    input.select();
  };
  const end=(input,{commit,restoreFocus})=>{
    const edit=titleEdits.get(input);
    if(!edit)return;
    const state=getState(),name=input.value.trim();
    if(commit && [...name].length>80 && restoreFocus) {
      input.setCustomValidity(t('名称不能超过 80 个字符','The name must be 80 characters or fewer'));
      input.reportValidity();
      return;
    }
    closeTitleEditor(input,restoreFocus);
    if(commit && name && [...name].length<=80 && name!==edit.title && canEditTitle(state) &&
      state.organizer.selectedCollectionId===edit.selectedCollectionId && state.organizer.title===edit.title)
      save(edit.selectedCollectionId,name);
  };
  const dblclick=event=>{
    const label=event.target.closest?.('[data-organizer-title]');
    if(label && event.button===0)begin(label);
  };
  const click=event=>{
    const label=event.target.closest?.('[data-organizer-title]');
    if(label && event.detail===0)begin(label);
  };
  const keydown=event=>{
    if(event.isComposing||event.keyCode===229)return;
    if(event.target.matches?.('[data-organizer-title-input]') && ['Enter','Escape'].includes(event.key)) {
      event.preventDefault();
      end(event.target,{commit:event.key==='Enter',restoreFocus:true});
    } else if(event.target.matches?.('[data-organizer-title]') && event.key==='F2') {
      event.preventDefault();
      begin(event.target);
    }
  };
  const focusout=event=>{
    if(titleEdits.has(event.target))end(event.target,{commit:true,restoreFocus:false});
  };
  const input=event=>{
    if(titleEdits.has(event.target))event.target.setCustomValidity('');
  };
  const handlers={dblclick,click,keydown,focusout,input};
  for(const [event,handler] of Object.entries(handlers))root.addEventListener(event,handler);
  return ()=>{for(const [event,handler] of Object.entries(handlers))root.removeEventListener(event,handler);};
}

export function syncOrganizerControls(root,state){
  const disabled=state.organizerStatus==='saving';
  root.querySelectorAll('[data-action="organizer-toggle"]').forEach(button=>{
    const enabled=organizerDisplayedEnabled(state);
    button.classList.toggle('checked',enabled);button.setAttribute('aria-checked',String(enabled));button.disabled=disabled;
    button.setAttribute('aria-busy',String(disabled));
    button.title=disabled?organizerStatus(state):'';
  });
  root.querySelectorAll('[data-organizer-pending]').forEach(label=>{
    label.textContent=disabled?organizerStatus(state):'';label.hidden=!disabled;
  });
  syncSettingsSelect(root,'organizer-material',state.organizer.material,materials(),disabled);
  const title=root.querySelector('[data-organizer-title]');
  if(title) {
    if(title.textContent!==state.organizer.title)title.textContent=state.organizer.title;
    const input=title.nextElementSibling,editing=input&&titleEdits.get(input);
    const editable=canEditTitle(state);
    if(editing && (!editable || editing.selectedCollectionId!==state.organizer.selectedCollectionId ||
      editing.title!==state.organizer.title))closeTitleEditor(input);
    syncSettingsControlBusy(title,!editable);
  }
  syncSettingsRange(root,'organizer-icon-scale',state.organizer.iconScale??70,50,120,'%',disabled);
  syncSettingsRange(root,'organizer-icon-spacing',state.organizer.iconSpacing??8,0,24,' px',disabled);
  root.querySelectorAll('[data-action="organizer-show-names"]').forEach(button=>{
    const enabled=state.organizer.showNames??true;
    button.classList.toggle('checked',enabled);button.setAttribute('aria-checked',String(enabled));button.disabled=disabled;
  });
  root.querySelectorAll('[data-action="organizer-collect-new"]').forEach(button=>{
    const enabled=state.organizer.collectNew??true;
    button.classList.toggle('checked',enabled);button.setAttribute('aria-checked',String(enabled));button.disabled=disabled;
  });
  const reset=root.querySelector('[data-action="organizer-reset"]');if(reset)reset.disabled=disabled;
  const status=root.querySelector('[data-settings-scope="organizer"] .status');
  if(status){status.textContent=organizerStatus(state);status.hidden=!status.textContent;status.setAttribute('role',state.organizerStatus==='error'?'alert':'status');status.classList.toggle('error',state.organizerStatus==='error');}
}
