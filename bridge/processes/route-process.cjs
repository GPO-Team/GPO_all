const {createGatewayClient} = require("../adapters/gateway-http-client.cjs");
const path = require("path");
const { Pool } = require("pg");
const { createAccountService } = require("../services/account-service.cjs");
const { createGroupService } = require("../services/group-service.cjs");
const { createAdminService } = require("../services/admin-service.cjs");
const { createMailer } = require("../services/mailer.cjs");
const {createSqliteRepository} = require("../repositories/sqlite-repository.cjs");
const {createPostgresWarehouseRepository} = require("../repositories/postgres-warehouse-repository.cjs");
const {createWarehouseRepository} = require("../repositories/warehouse-repository.cjs");
const {createWarehouseService} = require("../services/warehouse-service.cjs");
const {createMissionService} = require("../services/mission-service.cjs");
const {createRouteService} = require("../services/route-service.cjs");
const defaultConfig = require("../config/runtime-config.cjs");
const {createRouteServer:defaultCreateRouteServer} = require("../servers/route-server.cjs");
const startRouteProcess = ({config=defaultConfig,createRouteServer=defaultCreateRouteServer,
  createSimulatorAdapter=createGatewayClient,createMissionRepository=createSqliteRepository,
  createWarehouseStorage=createSqliteRepository}={}) => {
  const adapter=createSimulatorAdapter({baseUrl:config.GATEWAY_URL,token:config.GATEWAY_TOKEN});
  const repository=createMissionRepository({directory:config.MISSION_STATE_DIR});
  const warehouseDirectory=path.join(config.MISSION_STATE_DIR,"warehouse");
  const warehouseRepository=config.WAREHOUSE_POSTGRES
    ? createPostgresWarehouseRepository({connection:config.WAREHOUSE_POSTGRES,legacyDirectory:warehouseDirectory})
    : createWarehouseRepository({repository:createWarehouseStorage({directory:warehouseDirectory})});
  const missionService=createMissionService({repository,adapter});
  const warehouseService=createWarehouseService({repository:warehouseRepository,missionService,
    getControllerSession:adapter.getControllerSession});
  const groupWarehouses = new Map();
  const warehouseForGroup = groupId => {
    if (!groupWarehouses.has(groupId)) {
      const storage = createWarehouseStorage({ directory: path.join(config.MISSION_STATE_DIR, "group-warehouses", String(groupId)) });
      const repository = createWarehouseRepository({ repository: storage });
      const groupMissions = {
        ...missionService,
        submit: (payload, context) => missionService.submit(payload, { ...context, groupId }),
        get: id => missionService.get(id, groupId),
        cancel: id => missionService.cancel(id, groupId),
        resume: id => missionService.resume(id, groupId),
      };
      groupWarehouses.set(groupId, { repository, service: createWarehouseService({
        repository, missionService: groupMissions, getControllerSession: adapter.getControllerSession,
      }) });
    }
    return groupWarehouses.get(groupId).service;
  };
  const routeService=createRouteService({missionService});
  const accountPool = config.DATABASE_URL
    ? new Pool({ connectionString: config.DATABASE_URL, connectionTimeoutMillis: 5000, statement_timeout: 5000 })
    : null;
  accountPool?.on("error", error => console.error(JSON.stringify({service:"accounts",code:"connection_lost",error:error.message})));
  const mailer = accountPool && createMailer({ config });
  const requireEmailVerification = config.AUTH_REQUIRE_EMAIL_VERIFICATION !== false;
  const allowUnauthenticated = config.ALLOW_UNAUTHENTICATED_ROUTE === true;
  const accounts = accountPool && createAccountService(accountPool, { mailer, requireEmailVerification });
  const groups = accountPool && createGroupService(accountPool, accounts);
  const admin = accountPool && createAdminService(accountPool, accounts);
  if (accounts) void accounts.checkDatabase();
  else console.warn(JSON.stringify({service:"accounts",code:"accounts_disabled",
    error:allowUnauthenticated
      ? "DATABASE_URL is not set: mission and warehouse APIs are running in demo mode."
      : "DATABASE_URL is not set: sign-in and protected route APIs are unavailable."}));
  if (mailer && !mailer.configured) console.warn(JSON.stringify({service:"mail",code:"smtp_not_configured",
    error: requireEmailVerification
      ? "SMTP_HOST is not set: confirmation links are written to this log and password recovery is unavailable."
      : "SMTP_HOST is not set: email confirmation is disabled and password recovery is unavailable."}));
  let inFlight=false, stopped=false, tickPromise;
  const tick=async()=>{
    if(inFlight || stopped)return;
    inFlight=true;
    try {await repository.ready();await missionService.reconcile();await warehouseService.reconcile();await Promise.all([...groupWarehouses.values()].map(({service}) => service.reconcile()));}
    catch(error){console.error(JSON.stringify({service:"missions",code:"reconcile_failed",error:error.message}));}
    finally {inFlight=false;}
  };
  const timer=setInterval(()=>{tickPromise=tick();},1000);
  timer.unref();
  const server=createRouteServer({routeService,missionService,warehouseService,warehouseForGroup,accounts,groups,admin,
    requireAuth:!allowUnauthenticated,
    passwordResetAvailable:Boolean(mailer?.configured),
    trustProxy:config.TRUST_PROXY,
    ready:async()=>{
      if (!accounts && !allowUnauthenticated) throw new Error("DATABASE_URL is required");
      await repository.ready();await warehouseService.ready();await adapter.ready();await accounts?.ready();
    },
    host:config.ROUTE_BIND_HOST || config.BRIDGE_HOST,port:config.ROUTE_PORT});
  const close=server.close;
  server.close=async()=>{
    stopped=true;clearInterval(timer);
    try {await tickPromise;await close();}
    finally {
      // Release each owned resource even when another cleanup step fails.
      try {await warehouseService.drain();}
      finally {
        await Promise.allSettled([...groupWarehouses.values()].map(async ({ service, repository }) => {
          try { await service.drain(); } finally { await repository.close(); }
        }));
        try {await adapter.close?.();}
        finally {
          try {await repository.close?.();}
          finally {try {await warehouseRepository.close?.();} finally {mailer?.close();await accountPool?.end();}}
        }
      }
    }
  };
  return server;
};
module.exports={startRouteProcess};
