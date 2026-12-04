"use strict";
(() => {
  const U=window.UBRC;let submitting=false,loaded=false,checking=false;
  async function status() {
    if(checking)return;checking=true;
    try {
      const data=await U.api("/provision/status",{auth:false});U.el("setup-info").textContent=data.device_id+" · "+data.ap_ssid+" · 配网地址 "+data.ap_ip_address;
      if(!loaded){const c=data.saved_network;U.el("device_name").value=c.device_name;if(c.configured)for(const f of ["ssid","ip_address","netmask","gateway","dns"])U.el(f).value=c[f];loaded=true;}
      U.el("show-token").disabled=U.el("reset-token").disabled=!data.token_access_allowed;
      if(!data.token_access_allowed)U.message("token-message","如需查看或重置，请长按实体配网键3秒。");
      if(data.config_state==="failed"){U.message("setup-message","连接验证失败，已保留原配置："+data.config_error,true);submitting=false;U.el("save-network").disabled=false;}
      if(data.config_state==="saved")U.message("setup-message","已验证并保存，热点即将关闭，请访问静态IP。");
    }catch(error){U.message("setup-message",submitting?"配网连接已变化。请等待约30秒，使用下方设备或配网地址查询；不会重复提交。":error.message,!submitting);}finally{checking=false;}
  }
  U.el("scan").onclick=async()=>{
    U.el("scan").disabled=true;
    try{const data=await U.api("/provision/scan",{auth:false,timeout:15000}),list=U.el("networks");while(list.options.length>1)list.remove(1);for(const n of data.networks){const option=document.createElement("option");option.value=n.ssid;option.textContent=(n.ssid||"隐藏网络")+" / "+n.rssi+" dBm"+(n.secure?" / 加密":" / 开放");list.appendChild(option);}U.message("setup-message","扫描完成。");}
    catch(error){U.message("setup-message",error.message,true);}finally{U.el("scan").disabled=false;}
  };
  U.el("networks").onchange=()=>{U.el("ssid").value=U.el("networks").value;};
  U.el("network-form").onsubmit=async event=>{
    event.preventDefault();if(submitting)return;submitting=true;U.el("save-network").disabled=true;
    try {
      const body={request_id:U.id()};for(const f of ["ssid","password","device_name","ip_address","netmask","gateway","dns"])body[f]=U.el(f).value;
      const data=await U.api("/provision/config",{auth:false,method:"POST",json:body});U.message("setup-message","正在验证候选网络，最多约30秒。旧配置仍保留。");
      const area=U.el("new-address");area.textContent="验证成功后访问：";const target=document.createElement("a");target.href="http://"+data.candidate_ip;target.textContent=target.href;area.appendChild(target);area.appendChild(document.createTextNode("；若需重连配网热点，访问："));const setup=document.createElement("a");setup.href="http://"+data.setup_ip_address+"/provision";setup.textContent=setup.href;area.appendChild(setup);
    }catch(error){submitting=false;U.el("save-network").disabled=false;U.message("setup-message",error.message+" 不会自动重发配置。",true);}
  };
  U.el("show-token").onclick=async()=>{try{const d=await U.api("/provision/token",{auth:false});U.el("device-token").value=d.token;U.message("token-message","请妥善保存，此页面不会把Token写入日志。");}catch(error){U.message("token-message",error.message,true);}};
  U.el("reset-token").onclick=async()=>{if(!confirm("重新生成后，旧Token将立即失效。是否继续？"))return;try{const d=await U.api("/provision/token",{auth:false,method:"POST",json:{request_id:U.id()}});U.el("device-token").value=d.token;U.message("token-message","新Token已保存。");}catch(error){U.message("token-message",error.message+" 请先查看当前Token，不要自动重置。",true);}};
  setInterval(status,1000);status();
})();
