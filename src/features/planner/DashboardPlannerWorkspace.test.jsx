// @vitest-environment jsdom
import React, { act } from "react";
import { MemoryRouter } from "react-router-dom";
import { createRoot } from "react-dom/client";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import DashboardPlannerWorkspace from "./DashboardPlannerWorkspace";
import { usePlannerSidebarState } from "./hooks/usePlannerSidebarState";

vi.mock("../../components/dashboard/PlannerCanvas", () => ({ default: () => <main>Карта</main> }));
vi.mock("../../components/dashboard/PlannerLeftSidebar", () => ({ default: ({ onCollapse }) => <button onClick={onCollapse}>Закрыть слева</button> }));
vi.mock("../../components/dashboard/PlannerRightSidebar", () => ({ default: ({ onCollapse, simulationExpanded, onSimulationExpand }) => <>
  <button onClick={onCollapse}>Закрыть справа</button>
  <button onClick={onSimulationExpand}>{simulationExpanded ? "Свернуть симуляцию" : "Раскрыть симуляцию"}</button>
</> }));
let root, container;
beforeEach(() => {
  globalThis.IS_REACT_ACT_ENVIRONMENT = true;
  localStorage.clear();
  window.matchMedia = vi.fn(() => ({ matches: false, addEventListener: vi.fn(), removeEventListener: vi.fn() }));
  container = document.createElement("div");
  root = createRoot(container);
});
afterEach(async () => { await act(async () => root.unmount()); });

function Harness({ cancel = vi.fn() }) {
  const state = usePlannerSidebarState();
  return <MemoryRouter><DashboardPlannerWorkspace {...state} canvasProps={{}} rightSidebarProps={{}} leftSidebarProps={{ mission: { status: "running" }, onCancelMission: cancel }} /></MemoryRouter>;
}
const click = async (text) => act(async () => [...container.querySelectorAll("button")].find(button => button.textContent.includes(text)).click());

it("shows labelled openers when both panels are collapsed and restores each panel", async () => {
  await act(async () => root.render(<Harness />));
  expect(container.querySelector("#planner-right-panel:not([hidden])")).toBeNull();
  await click("Закрыть слева");
  expect(container.querySelectorAll(".workspace-panel:not([hidden])")).toHaveLength(0);
  expect(container.querySelectorAll('button[aria-controls^="planner-"][aria-expanded="false"]')).toHaveLength(2);
  await act(async () => container.querySelector('button[aria-controls="planner-left-panel"]').click());
  expect(container.querySelector("#planner-left-panel:not([hidden])")).not.toBeNull();
  await act(async () => container.querySelector('button[aria-controls="planner-right-panel"]').click());
  expect(container.querySelector("#planner-right-panel:not([hidden])")).not.toBeNull();
});

it("switches panels on narrow screens without shrinking the map to zero", async () => {
  window.matchMedia.mockReturnValue({ matches: true, addEventListener: vi.fn(), removeEventListener: vi.fn() });
  await act(async () => root.render(<Harness />));
  expect(container.querySelectorAll(".workspace-panel:not([hidden])")).toHaveLength(1);
  await act(async () => container.querySelector('button[aria-controls="planner-right-panel"]').click());
  expect(container.querySelector("#planner-left-panel:not([hidden])")).toBeNull();
  expect(container.querySelector("#planner-right-panel:not([hidden])")).not.toBeNull();
});

it("expands simulation on the right while keeping the map mounted", async () => {
  await act(async () => root.render(<Harness />));
  await act(async () => container.querySelector('button[aria-controls="planner-right-panel"]').click());
  await click("Раскрыть симуляцию");
  expect(container.querySelector("#planner-right-panel").classList.contains("workspace-panel-simulation-expanded")).toBe(true);
  expect(container.textContent).toContain("Карта");
  expect(container.textContent).not.toContain("Симуляция · крупный вид");
  await click("Свернуть симуляцию");
  expect(container.querySelector("#planner-right-panel").classList.contains("workspace-panel-simulation-expanded")).toBe(false);
});
