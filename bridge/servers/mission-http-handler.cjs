const {isAllowedOrigin}=require("../protocol/origin-policy.cjs");
const {sendJson,sendError}=require("./service-http.cjs");
const publicMission = mission => ({ok:true,missionId:mission.missionId,operationType:mission.operationType || "route",status:mission.status,
  failureReason:mission.failureReason || null,
  sceneRevision:mission.command?.sceneRevision,createdAt:mission.createdAt,updatedAt:mission.updatedAt,
  feedbackFresh:mission.feedbackFresh,lastFeedbackAt:mission.lastFeedbackAt,connectionError:mission.connectionError,
  stage:mission.stage,progress:mission.progress,errorCode:mission.errorCode,attached:mission.attached,onPlatform:mission.onPlatform,
  recoveryEpoch:mission.recoveryEpoch,controllerRecoveryEpoch:mission.controllerRecoveryEpoch,resumeDelivered:mission.resumeDelivered,resumeError:mission.resumeError,
  controllerBootId:mission.controllerBootId,objectPose:mission.objectPose,manipulator:mission.manipulator});
const createMissionHttpHandler = ({missionService,getStatus,ready=async()=>true}) => async(request,response)=>{
  if(!isAllowedOrigin(request.headers.origin))return sendJson(response,403,{ok:false,error:"Origin is not allowed."});
  if(request.headers.origin){response.setHeader("Access-Control-Allow-Origin",request.headers.origin);response.setHeader("Vary","Origin");}
  if(request.method==="OPTIONS"){
    response.setHeader("Access-Control-Allow-Methods","GET, POST, OPTIONS");
    response.setHeader("Access-Control-Allow-Headers","Authorization, Content-Type, X-GPO-Group");response.writeHead(204);response.end();return;
  }
  try {
    const pathname=new URL(request.url,"http://localhost").pathname;
    if(request.method==="GET" && pathname==="/health")return sendJson(response,200,{ok:true,service:"missions",...getStatus()});
    if(request.method==="GET" && pathname==="/ready"){await ready();return sendJson(response,200,{ok:true,service:"missions"});}
    const groupId = request.user?.group_id;
    if(request.method==="GET" && pathname==="/api/missions")return sendJson(response,200,{ok:true,missions:(await missionService.list(groupId)).map(publicMission)});
    const match=pathname.match(/^\/api\/missions\/([^/]+)(\/(cancel|resume))?$/);
    if(match && missionService){
      const id=decodeURIComponent(match[1]);
      if(request.method==="POST" && match[3]==="cancel")return sendJson(response,202,publicMission(await missionService.cancel(id, groupId)));
      if(request.method==="POST" && match[3]==="resume")return sendJson(response,202,publicMission(await missionService.resume(id, groupId)));
      if(request.method==="GET" && !match[2]){
        const mission=await missionService.get(id, groupId);
        return mission ? sendJson(response,200,publicMission(mission)) : sendJson(response,404,{ok:false,error:"Mission not found."});
      }
    }
    sendJson(response,404,{ok:false,error:"Not found."});
  } catch(error){sendError(response,error);}
};
module.exports={createMissionHttpHandler,publicMission};
