import { useEffect, useState } from "react";
import AppHeader from "../../components/AppHeader";
import PlannerCanvas from "../../components/dashboard/PlannerCanvas";
import PlannerLeftSidebar from "../../components/dashboard/PlannerLeftSidebar";
import PlannerRightSidebar from "../../components/dashboard/PlannerRightSidebar";

export default function DashboardPlannerWorkspace({
  canvasProps,
  leftSidebarProps,
  plannerUiState,
  rightSidebarProps,
  setSidebarCollapsed,
}) {
  const [compact, setCompact] = useState(
    () => window.matchMedia("(max-width: 1199px)").matches,
  );
  const [simulationExpanded, setSimulationExpanded] = useState(false);
  useEffect(() => {
    const media = window.matchMedia("(max-width: 1199px)");
    const update = () => setCompact(media.matches);
    media.addEventListener("change", update);
    return () => media.removeEventListener("change", update);
  }, []);
  const leftOpen = !plannerUiState.leftCollapsed;
  useEffect(() => {
    if (compact && simulationExpanded && !plannerUiState.rightCollapsed && leftOpen) setSidebarCollapsed("leftCollapsed", true);
  }, [compact, simulationExpanded, plannerUiState.rightCollapsed, leftOpen, setSidebarCollapsed]);
  const rightOpen = !plannerUiState.rightCollapsed && !(compact && leftOpen);
  const toggle = (side, open) => {
    if (compact && !open)
      setSidebarCollapsed(
        side === "leftCollapsed" ? "rightCollapsed" : "leftCollapsed",
        true,
      );
    setSidebarCollapsed(side, open);
  };
  return (
    <div className="planner-workspace flex flex-col overflow-hidden bg-slate-100 text-slate-900">
      <AppHeader />
      <div className="relative flex min-h-0 flex-1 overflow-hidden workspace-body">
        <div
          hidden={!leftOpen}
          id="planner-left-panel"
          className="workspace-panel workspace-panel-left"
        >
          <PlannerLeftSidebar
            {...leftSidebarProps}
            onCollapse={() => setSidebarCollapsed("leftCollapsed", true)}
          />
        </div>
        <main className="flex min-h-0 min-w-0 flex-1 flex-col">
          <nav
            className="workspace-viewbar flex shrink-0 flex-wrap items-center gap-2 border-b border-slate-200 bg-white px-3 py-2"
            aria-label="Рабочее окно"
          >
            {!leftOpen && (
              <button
                type="button"
                onClick={() => toggle("leftCollapsed", false)}
                aria-controls="planner-left-panel"
                aria-expanded={false}
                className="planner-panel-open"
              >
                Планировщик
                <span aria-hidden>{">"}</span>
              </button>
            )}
            <div className="ml-auto flex items-center gap-3">
              {canvasProps.editingLocked && !canvasProps.isOptimizing && (
                <span role="status" className="text-xs text-amber-800">
                  Граф заблокирован на время миссии
                </span>
              )}
              {!rightOpen && (
                <button
                  type="button"
                  onClick={() => toggle("rightCollapsed", false)}
                  aria-controls="planner-right-panel"
                  aria-expanded={false}
                  className="planner-panel-open"
                >
                  <span aria-hidden>{"<"}</span>
                  Телеметрия и карта
                </button>
              )}
            </div>
          </nav>
          <div className="flex min-h-0 flex-1">
            <PlannerCanvas {...canvasProps} />
          </div>
        </main>
        <div
          hidden={!rightOpen}
          id="planner-right-panel"
          className={`workspace-panel workspace-panel-right ${simulationExpanded ? "workspace-panel-simulation-expanded" : ""}`}
        >
          <PlannerRightSidebar
            {...rightSidebarProps}
            simulationExpanded={simulationExpanded}
            onSimulationExpand={() => setSimulationExpanded(value => !value)}
            onCollapse={() => setSidebarCollapsed("rightCollapsed", true)}
          />
        </div>
      </div>
    </div>
  );
}
