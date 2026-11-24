// @vitest-environment jsdom
import { act } from "react";
import { createRoot } from "react-dom/client";
import { MemoryRouter } from "react-router-dom";
import { expect, it, vi } from "vitest";
import { clearSession, saveSession } from "../lib/auth/authSession";
import Account from "./Account";

it("updates ownership controls immediately after transferring the group", async () => {
  const container = document.createElement("div");
  document.body.append(container);
  const root = createRoot(container);
  const profile = {
    username: "anna",
    group: { name: "Команда", owner_id: 1 },
    members: [
      { id: 1, username: "anna", role: "owner" },
      { id: 2, username: "boris", role: "member" },
    ],
    invitations: [],
  };
  const transferResult = {
    ...profile,
    group: { ...profile.group, owner_id: 2 },
    members: [
      { id: 1, username: "anna", role: "member" },
      { id: 2, username: "boris", role: "owner" },
    ],
  };
  const fetch = vi.fn()
    .mockResolvedValueOnce(new Response(JSON.stringify(profile)))
    .mockResolvedValueOnce(new Response(JSON.stringify(transferResult)));
  vi.stubGlobal("IS_REACT_ACT_ENVIRONMENT", true);
  vi.stubGlobal("fetch", fetch);
  vi.spyOn(window, "confirm").mockReturnValue(true);
  saveSession({ token: "real-session", user: { login: "anna" } });

  try {
    const button = label => [...container.querySelectorAll("button")].find(item => item.textContent === label);
    await act(async () => root.render(<MemoryRouter><Account /></MemoryRouter>));
    expect(button("Повысить")).toBeDefined();

    await act(async () => button("Передать владение").click());
    expect(fetch).toHaveBeenLastCalledWith(expect.stringMatching(/\/group\/transfer$/), expect.objectContaining({
      method: "POST",
      body: JSON.stringify({ userId: 2 }),
    }));
    expect(button("Передать владение")).toBeUndefined();
    expect(button("Повысить")).toBeUndefined();
    expect(button("Выйти из группы")).toBeDefined();
  } finally {
    await act(async () => root.unmount());
    container.remove();
    clearSession();
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
  }
});
