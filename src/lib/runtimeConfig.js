const toPort = (value, fallback) => {
  const parsed = Number.parseInt(value, 10);
  if (!Number.isInteger(parsed) || parsed <= 0 || parsed > 65535) return fallback;
  return parsed;
};

const toHost = (value, fallback) => {
  const normalized = String(value || "").trim();
  return normalized || fallback;
};

export const BRIDGE_HOST = toHost(import.meta.env.VITE_BRIDGE_HOST, "127.0.0.1");
export const TELEMETRY_PORT = toPort(import.meta.env.VITE_TELEMETRY_PORT, 9001);
export const ROUTE_PORT = toPort(import.meta.env.VITE_ROUTE_PORT, 9002);
export const SOLVER_PORT = toPort(import.meta.env.VITE_SOLVER_PORT, 9003);

export const TELEMETRY_WS_URL = import.meta.env.VITE_TELEMETRY_URL || `ws://${BRIDGE_HOST}:${TELEMETRY_PORT}`;
export const ROUTE_WS_URL = import.meta.env.VITE_ROUTE_URL || `ws://${BRIDGE_HOST}:${ROUTE_PORT}/ui`;
export const SOLVER_API_BASE_URL = (import.meta.env.VITE_PLANNING_URL || `http://${BRIDGE_HOST}:${SOLVER_PORT}`).replace(/\/$/, "");
export const SOLVER_ROUTE_URL = `${SOLVER_API_BASE_URL}/api/solve-route`;
export const PREPARE_ROUTE_URL = `${SOLVER_API_BASE_URL}/api/prepare-route`;
export const IMPORT_GRAPH_URL = `${SOLVER_API_BASE_URL}/api/import-graph`;
export const MAP_EXPORT_URL = `${SOLVER_API_BASE_URL}/api/map-export`;
export const SOLVER_HEALTH_URL = `${SOLVER_API_BASE_URL}/health`;

export const MISSION_API_BASE_URL = (import.meta.env.VITE_MISSION_URL || `http://${BRIDGE_HOST}:${ROUTE_PORT}`).replace(/\/$/, "");

export const AUTH_LOGIN_URL = import.meta.env.VITE_AUTH_LOGIN_URL || `${MISSION_API_BASE_URL}/api/auth/login`;
const envFlag = (value, fallback) => (value === "1" ? true : value === "0" ? false : fallback);
export const AUTH_MOCK = import.meta.env.VITE_AUTH_MOCK === "1";
// Вход обязателен по умолчанию; демо-режим без входа включается явно через VITE_AUTH_REQUIRED=0.
export const AUTH_REQUIRED = envFlag(import.meta.env.VITE_AUTH_REQUIRED, true);
