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
    await act(async () => root.render(<MemoryRouter initialEntries={["/account"]}><Account /></MemoryRouter>));
    expect(container.querySelector('.account-navigation [aria-current="page"]').textContent).toBe("Профиль");
    await act(async () => button("Группы и приглашения").click());
    expect(container.querySelector('.account-navigation [aria-current="page"]').textContent).toBe("Группы и приглашения");
    expect(button("Повысить")).toBeDefined();

    await act(async () => button("Передать владение").click());
    expect(fetch).toHaveBeenCalledTimes(1);
    expect(container.querySelector("dialog").hasAttribute("open")).toBe(true);
    await act(async () => button("Отмена").click());
    expect(fetch).toHaveBeenCalledTimes(1);
    expect(container.querySelector("dialog")).toBeNull();
    await act(async () => button("Передать владение").click());
    await act(async () => button("Передать").click());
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

it("shows security actions in the security section", async () => {
  const view = await renderAccount([{ username: "anna", email: "anna@example.org",
    account: { role: "user", permissions: [] }, group: null, groups: [], invitations: [], members: [] }]);
  try {
    const signOut = view.buttons("Выйти на всех устройствах")[0];
    expect(signOut.closest("section").hidden).toBe(true);
    await act(async () => view.buttons("Безопасность")[0].click());
    expect(signOut.closest("section").hidden).toBe(false);
    expect(view.container.querySelector('.account-navigation [aria-current="page"]').textContent).toBe("Безопасность");
  } finally { await view.cleanup(); }
});

const renderAccount = async (responses) => {
  const container = document.createElement("div");
  document.body.append(container);
  const root = createRoot(container);
  const fetch = vi.fn();
  for (const response of responses) fetch.mockResolvedValueOnce(new Response(JSON.stringify(response)));
  vi.stubGlobal("IS_REACT_ACT_ENVIRONMENT", true);
  vi.stubGlobal("fetch", fetch);
  vi.spyOn(window, "confirm").mockReturnValue(true);
  saveSession({ token: "real-session", user: { login: "anna" } });
  await act(async () => root.render(<MemoryRouter initialEntries={["/account"]}><Account /></MemoryRouter>));
  const cleanup = async () => {
    await act(async () => root.unmount());
    container.remove();
    clearSession();
    vi.restoreAllMocks();
    vi.unstubAllGlobals();
  };
  const buttons = label => [...container.querySelectorAll("button")].filter(item => item.textContent === label);
  return { container, fetch, buttons, cleanup };
};

it("lets a manager invite and remove regular members only", async () => {
  const profile = {
    username: "anna",
    account: { role: "user", permissions: [] },
    group: { name: "Команда", owner_id: 1 },
    members: [
      { id: 1, username: "boss", role: "owner" },
      { id: 2, username: "anna", role: "manager" },
      { id: 3, username: "chris", role: "manager" },
      { id: 4, username: "dima", role: "member" },
    ],
    invitations: [],
  };
  const view = await renderAccount([profile]);
  try {
    expect(view.container.querySelector("form input")).not.toBeNull();
    expect(view.buttons("Исключить")).toHaveLength(1);
    expect(view.buttons("Повысить")).toHaveLength(0);
    expect(view.buttons("Передать владение")).toHaveLength(0);
    expect(view.buttons("Удалить группу")).toHaveLength(0);
    expect(view.buttons("Выйти из группы")).toHaveLength(1);
  } finally { await view.cleanup(); }
});

it("lets the owner delete the group", async () => {
  const profile = {
    username: "anna",
    account: { role: "user", permissions: [] },
    group: { name: "Команда", owner_id: 1 },
    members: [{ id: 1, username: "anna", role: "owner" }],
    invitations: [],
  };
  const view = await renderAccount([profile, { ...profile, group: null, members: [] }]);
  try {
    await act(async () => view.buttons("Удалить группу")[0].click());
    await act(async () => view.buttons("Удалить")[0].click());
    expect(view.fetch).toHaveBeenLastCalledWith(expect.stringMatching(/\/group\/delete$/), expect.objectContaining({ method: "POST" }));
    expect(view.container.textContent).toContain("Группа удалена.");
    expect(view.buttons("Создать группу")).toHaveLength(1);
  } finally { await view.cleanup(); }
});

it("shows account administration to admins and never offers self-modification", async () => {
  const profile = {
    username: "anna",
    account: { role: "admin", permissions: ["users.manage", "users.view"] },
    group: null, members: [], invitations: [],
  };
  const users = [
    { id: 1, username: "anna", email: "anna@example.org", role: "admin", is_active: true, email_verified: true },
    { id: 2, username: "boris", email: "boris@example.org", role: "user", is_active: true, email_verified: false },
  ];
  const view = await renderAccount([profile, { users }, { users: [users[0], { ...users[1], is_active: false }] }]);
  try {
    expect(view.container.textContent).toContain("Администратор");
    expect(view.container.textContent).toContain("почта не подтверждена");
    expect(view.buttons("Заблокировать")).toHaveLength(1);
    await act(async () => view.buttons("Заблокировать")[0].click());
    await act(async () => view.buttons("Применить")[0].click());
    expect(view.fetch).toHaveBeenLastCalledWith(expect.stringMatching(/\/admin\/users\/2$/), expect.objectContaining({
      method: "POST", body: JSON.stringify({ isActive: false }),
    }));
    expect(view.buttons("Разблокировать")).toHaveLength(1);
  } finally { await view.cleanup(); }
});
