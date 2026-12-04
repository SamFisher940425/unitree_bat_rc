"use strict";
(() => {
  const U=window.UBRC;U.setupToken();
  const states={idle:"空闲",accepted:"已受理",short_press:"短按中",release:"释放中",long_press:"长按中",completed:"动作已完成",failed:"动作失败"};
  let status=null,refreshing=false,sending=false,configured=false;
  let pending=sessionStorage.getItem("ubrc_pending_request")||"";
  function buttons() {
    U.el("trigger").disabled=!status||!status.ready||status.busy||!!status.fault||!U.token()||sending||!!pending;
    U.el("save-timing").disabled=!status||status.busy||!U.token()||sending||!!pending;
    U.el("reboot").disabled=!status||status.busy||!U.token()||sending;
  }
  function finish(record) {
    U.message("operation-message",(states[record.state]||record.state)+(record.error?"："+record.error.code:"")+"\n请求ID："+record.request_id,record.state==="failed");
    if(record.state==="completed"||record.state==="failed"){pending="";sessionStorage.removeItem("ubrc_pending_request");U.el("ack-unknown").classList.add("hidden");}
  }
  async function loadConfig() {
    const c=await U.api("/api/v1/config");U.el("short").value=c.short_press_ms;U.el("release").value=c.release_ms;U.el("long").value=c.long_press_ms;
    U.el("short").min=c.limits.short_min_ms;U.el("short").max=c.limits.short_max_ms;U.el("release").min=c.limits.release_min_ms;U.el("release").max=c.limits.release_max_ms;U.el("long").min=c.limits.long_min_ms;U.el("long").max=c.limits.long_max_ms;
    U.el("limits").textContent="实验保护：单次连续通电不超过"+c.limits.max_continuous_on_ms+"ms，累计不超过"+c.limits.max_total_on_ms+"ms。保存后断电保留。";configured=true;
  }
  async function refresh() {
    if(refreshing||!U.token()){buttons();return;}refreshing=true;
    try {
      status=await U.api("/api/v1/status");
      const io=status.io||{},level=v=>v===0?"低（0）":v===1?"高（1）":"未知";
      const fullScale=io.adc_full_scale===true,suffix=fullScale?"（满量程码换算）":"";
      U.el("adc-pin").textContent=io.adc_pin_mv==null?"不可用":(io.adc_pin_mv/1000).toFixed(3)+" V"+suffix;
      U.el("adc-raw").textContent=(io.adc_raw==null?"未知":io.adc_raw)+" / "+(io.adc_good_samples||0);
      U.el("adc-note").textContent=fullScale?"本次有"+io.adc_full_scale_samples+"次采样达到满量程码"+io.adc_raw_max+"。当前引脚与电池电压仍显示原始换算结果，实际输入电压无法由饱和码确定；此提示不禁止动作或升级。":"量程内按官方校准及分压系数换算，不做软件电压限幅。";
      U.el("io-coil").textContent=level(io.coil_en_level);U.el("io-vbus").textContent=level(io.vbus_input_level);
      U.el("io-key").textContent=level(io.config_key_input_level)+" / "+(io.config_key_pressed==null?"未知":io.config_key_pressed?"按下":"释放");
      U.el("battery").textContent=status.battery_mv===null?"不可用":(status.battery_mv/1000).toFixed(3)+" V"+suffix;
      U.el("wifi").textContent=status.wifi_connected?status.ip_address+" / "+status.wifi_rssi+" dBm":"未连接";
      U.el("vbus").textContent=status.usb_vbus_present===null?"未知":status.usb_vbus_present?"有供电":"无供电";
      U.el("estimate").textContent=({likely_on:"可能开启",likely_off:"可能关闭",unknown:"未知"})[status.target_power_estimate]||"未知";
      U.el("coil").textContent=status.coil_active?"已使能":"已关闭";U.el("state").textContent=status.ota_active?"固件升级中":states[status.operation_state]||status.operation_state;U.el("version").textContent=status.firmware_version;
      U.message("fault",status.fault?(U.messages[status.fault.code]||"设备状态："+status.fault.code):"");U.message("status-message","");
      if(!configured){const info=await U.api("/api/v1/info");U.el("device-name").textContent=info.device_name;await loadConfig();}
      if(pending){try{finish(await U.api("/api/v1/operations?request_id="+encodeURIComponent(pending)));}catch(error){U.message("operation-message","执行结果尚未确认。仅查询，不会重发。\n请求ID："+pending+"\n"+error.message,true);if(error.status===404)U.el("ack-unknown").classList.remove("hidden");}}
      else if(status.last_operation)finish(status.last_operation);
    }catch(error){status=null;U.message("status-message",error.message,true);}finally{refreshing=false;buttons();}
  }
  U.el("trigger").onclick=async()=>{
    if(sending||pending)return;sending=true;
    try{pending=U.id();sessionStorage.setItem("ubrc_pending_request",pending);buttons();U.message("operation-message","正在发送一次动作请求…");finish(await U.api("/api/v1/trigger",{method:"POST",json:{request_id:pending}}));}
    catch(error){if(error.status&&((error.status>=400&&error.status<500)||error.status===503)){pending="";sessionStorage.removeItem("ubrc_pending_request");}U.message("operation-message",error.message+(pending?"\n未收到明确结果，仅查询，不会重发。":""),true);}
    finally{sending=false;buttons();refresh();}
  };
  U.el("ack-unknown").onclick=()=>{if(!confirm("请先人工确认电池及控制器状态。清除记录不会补发动作，是否继续？"))return;pending="";sessionStorage.removeItem("ubrc_pending_request");U.el("ack-unknown").classList.add("hidden");U.message("operation-message","已清除待确认标记，未发送动作。");buttons();};
  U.el("timing-form").onsubmit=async event=>{
    event.preventDefault();sending=true;buttons();
    try{await U.api("/api/v1/config",{method:"PUT",json:{request_id:U.id(),short_press_ms:Number(U.el("short").value),release_ms:Number(U.el("release").value),long_press_ms:Number(U.el("long").value)}});U.message("config-message","时间参数已保存。");await loadConfig();}
    catch(error){U.message("config-message",error.message,true);}finally{sending=false;buttons();}
  };
  U.el("reboot").onclick=async()=>{
    if(!confirm("确认重启控制器？未完成的动作不会恢复。"))return;sending=true;buttons();
    try{await U.api("/api/v1/reboot",{method:"POST",json:{request_id:U.id()}});U.message("maintenance-message","设备即将重启，请稍后刷新。");}
    catch(error){U.message("maintenance-message",error.message+" 不会自动重发。",true);}finally{sending=false;status=null;buttons();}
  };
  window.addEventListener("token-changed",()=>{configured=false;status=null;refresh();});
  if(pending)U.message("operation-message","正在只读查询此前请求："+pending);
  setInterval(refresh,1000);refresh();
})();
