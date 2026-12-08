import { useState } from "react";
import { Link, useSearchParams } from "react-router-dom";
import AppHeader from "../components/AppHeader";
import { hasAccountSession } from "../lib/auth/authSession";
import WarehouseWorkspace from "@/features/warehouse/WarehouseWorkspace";
import { warehouseApi } from "@/features/warehouse/api";

const sharedWarehouseApi = (path, options) => warehouseApi(path, options, "shared");

export default function Warehouse() {
  const [params] = useSearchParams();
  const shared = params.get("workspace") === "shared";
  const [profile, setProfile] = useState(null);
  return (
    <div className="warehouse-page min-h-screen">
      <AppHeader onWorkspaceProfile={setProfile} />
      <main className="mx-auto max-w-[1600px] px-4 py-6 sm:px-8 sm:py-8">
        <div className="mb-6 flex flex-wrap items-end justify-between gap-3">
          <div>
            <h1 className="page-title">Склад и размещение</h1>
            <p className="mt-2 max-w-2xl text-sm leading-relaxed text-stone-500">
              Спланируйте стеллажи, зарегистрируйте груз и зарезервируйте подходящую ячейку.
            </p>
          </div>
          <span className="ui-notice">
            Доступ робота не проверен
          </span>
        </div>
        {hasAccountSession() && profile?.group && <nav aria-label="Рабочее пространство склада" className="workspace-tabs mb-4">
          <Link className="app-nav-link" to="/warehouse" aria-current={!shared ? "page" : undefined}>Склад активной группы</Link>
          <Link className="app-nav-link" to="/warehouse?workspace=shared" aria-current={shared ? "page" : undefined}>Общий склад</Link>
        </nav>}
        {profile && !profile.group && <p className="mb-4 text-sm">Общий склад · выберите группу в верхнем меню, чтобы открыть её склад.</p>}
        <WarehouseWorkspace key={shared ? "shared" : "default"} api={shared ? sharedWarehouseApi : warehouseApi} />
      </main>
    </div>
  );
}
