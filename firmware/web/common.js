"use strict";
window.UBRC = (() => {
  const messages = {unauthorized:"Token 不正确或已失效。",device_busy:"设备正忙，请等待当前操作结束。",not_ready:"设备正在启动自检，请稍后查询。",low_battery:"电池电压不足，操作未受理。",adc_unavailable:"电池电压检测不可用，操作已禁用。",safety_fault:"通电保护已触发，请检查设备后重启。",operation_not_found:"近期记录中未找到该请求；这不能证明动作未执行。",invalid_parameter:"参数格式或范围不正确。",physical_presence_required:"请长按实体配网键3秒，再从配网热点访问。",ap_interface_required:"请连接设备配网热点后访问。",scan_busy:"当前无法扫描，请等待设备空闲。",storage_error:"保存未得到确认，请重新查询设备状态。",invalid_firmware:"固件格式、芯片或完整性校验失败。",firmware_too_large:"固件超过可用升级分区。",ota_active:"设备正在升级。"};
  function id() {
    const bytes=new Uint8Array(16);
    if(!window.crypto||!window.crypto.getRandomValues)throw new Error("浏览器不支持安全随机请求ID，请使用Python客户端。");
    window.crypto.getRandomValues(bytes);bytes[6]=(bytes[6]&15)|64;bytes[8]=(bytes[8]&63)|128;
    const h=Array.from(bytes,b=>b.toString(16).padStart(2,"0")).join("");
    return h.slice(0,8)+"-"+h.slice(8,12)+"-"+h.slice(12,16)+"-"+h.slice(16,20)+"-"+h.slice(20);
  }
  const el=name=>document.getElementById(name);
  const token=()=>sessionStorage.getItem("ubrc_token")||"";
  function setToken(value){if(value)sessionStorage.setItem("ubrc_token",value.trim());else sessionStorage.removeItem("ubrc_token");}
  function message(name,text,error=false){const node=el(name);if(node){node.textContent=text;node.className="message"+(error?" error":"");}}
  async function api(path,options={}) {
    const controller=new AbortController(),timer=setTimeout(()=>controller.abort(),options.timeout||6000);
    const headers={};if(options.auth!==false)headers.Authorization="Bearer "+token();
    const request={method:options.method||"GET",headers,signal:controller.signal,cache:"no-store"};
    if(options.json!==undefined){headers["Content-Type"]="application/json";request.body=JSON.stringify(options.json);}
    try {
      const response=await fetch(path,request),data=await response.json();
      if(!response.ok){const code=data.error&&data.error.code||"request_failed";const error=new Error(messages[code]||("请求失败："+code));error.status=response.status;error.code=code;throw error;}
      return data;
    }catch(error){if(error.status)throw error;throw new Error("无法连接设备或响应不完整，请检查网络。");}
    finally{clearTimeout(timer);}
  }
  function setupToken() {
    if(!el("token"))return;el("token").value=token();
    el("save-token").onclick=()=>{setToken(el("token").value);message("auth-message","Token 已保存在当前浏览器会话。");window.dispatchEvent(new Event("token-changed"));};
    if(el("clear-token"))el("clear-token").onclick=()=>{setToken("");el("token").value="";message("auth-message","已清除当前会话Token。");window.dispatchEvent(new Event("token-changed"));};
  }
  return {el,id,api,message,token,setToken,setupToken,messages};
})();
