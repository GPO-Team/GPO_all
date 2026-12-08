import { useEffect, useRef, useState } from "react";
import { Navigate, useNavigate } from "react-router-dom";
import AppHeader from "../components/AppHeader";
import useConfirmation from "../components/useConfirmation";
import { groupRequest, listUsers, logoutEverywhere, updateUser } from "../lib/auth/groupApi";
import { clearSession, hasAccountSession } from "../lib/auth/authSession";

const groupRoles = { owner: "Владелец", manager: "Руководитель", member: "Участник" };
const globalRoles = { admin: "Администратор", user: "Пользователь" };
const errors = {
  already_in_group: "Вы уже состоите в этой группе.",
  invalid_group_name: "Введите название группы длиной до 255 символов без служебных символов.",
  username_too_short: "Логин должен содержать минимум 3 символа.",
  invalid_username: "Логин должен содержать от 3 до 64 латинских букв, цифр, символов _ или -.",
  user_not_found: "Пользователь с таким логином не найден.",
  invitee_in_group: "Этот пользователь уже состоит в группе.",
  invitation_exists: "Приглашение этому пользователю уже отправлено.",
  invalid_search: "Введите от 2 до 255 символов названия группы.",
  invalid_group: "Выберите группу из списка.",
  request_exists: "Заявка на вступление уже отправлена.",
  request_not_found: "Заявка уже обработана. Обновите список.",
  invitation_not_found: "Приглашение больше недоступно.",
  invalid_invitation: "Приглашение больше недоступно.",
  owner_required: "Действие доступно только владельцу группы.",
  manager_required: "Действие доступно владельцу и руководителям группы.",
  group_not_found: "Вы больше не состоите в этой группе.",
  member_not_found: "Пользователь больше не состоит в вашей группе.",
  invalid_member: "Пользователь больше не состоит в вашей группе.",
  cannot_manage_owner: "Владельца группы нельзя исключить или изменить его роль.",
  invalid_role: "Выберите роль «Участник» или «Руководитель».",
  inactive_member: "Этот пользователь сейчас неактивен.",
  transfer_required: "Перед выходом передайте владение группой или удалите её.",
  conflict: "Группа изменилась одновременно с вашим действием. Обновите страницу и повторите.",
  permission_denied: "Недостаточно прав для этого действия.",
  cannot_modify_self: "Нельзя заблокировать себя или изменить собственную роль.",
  user_owns_group: "Пользователь владеет группой: сначала нужно передать владение.",
  invalid_input: "Запрос отклонён. Проверьте данные.",
  not_found: "Действие не найдено. Обновите страницу.",
};
const errorMessage = error => Object.hasOwn(errors, error?.code)
  ? errors[error.code] : "Не удалось выполнить запрос. Попробуйте ещё раз.";

function GroupMembers({ profile, run, busy, confirm }) {
  const [username, setUsername] = useState("");
  const current = profile.members.find(member => member.username === profile.username);
  const isOwner = current?.role === "owner";
  const isStaff = isOwner || current?.role === "manager";
  const canRemove = member => member.role !== "owner" && (isOwner || (isStaff && member.role === "member"));

  return <>
    {isStaff && <form className="account-controls" onSubmit={async event => {
      event.preventDefault();
      if (await run("invite", { username }, "Приглашение отправлено.")) setUsername("");
    }}>
      <label>Пригласить по логину
        <input required maxLength={64} value={username} onChange={event => setUsername(event.target.value)} />
      </label>
      <button className="ui-button ui-button-primary" disabled={busy}>Пригласить</button>
    </form>}
    {(profile.requests || []).length > 0 && <section className="account-block">
      <h3>Заявки на вступление</h3>
      {profile.requests.map(request => <div className="account-row" key={request.id}>
        <strong>{request.username}</strong><div className="account-controls">
          <button disabled={busy} onClick={() => run("approve", { requestId: request.id }, "Заявка одобрена.")}>Принять</button>
          <button disabled={busy} onClick={() => run("reject", { requestId: request.id }, "Заявка отклонена.")}>Отклонить</button>
        </div>
      </div>)}
    </section>}
    <h3 className="mt-6 text-lg font-semibold">Участники</h3>
    <ul className="mt-2 divide-y divide-current/10">
      {profile.members.map(member => <li key={member.id} className="account-row">
        <div>
          <strong>{member.username}</strong>
          <div className="text-sm">{groupRoles[member.role]}{member.is_active === false ? " · заблокирован" : ""}</div>
        </div>
        {(canRemove(member) || (isOwner && member.role !== "owner")) && <div className="account-controls">
          {isOwner && member.role !== "owner" && <>
            <button className="app-nav-link" disabled={busy} onClick={() => run("role", {
              userId: member.id, role: member.role === "member" ? "manager" : "member",
            })}>{member.role === "member" ? "Повысить" : "Понизить"}</button>
            <button className="app-nav-link" disabled={busy} onClick={async () => {
              if (await confirm(`Передать группу пользователю ${member.username}? Вы станете обычным участником.`, "Передать")) run("transfer", { userId: member.id });
            }}>Передать владение</button>
          </>}
          {canRemove(member) && <button className="ui-button ui-button-danger" disabled={busy} onClick={async () => {
            if (await confirm(`Исключить ${member.username} из группы?`, "Исключить")) run("remove", { userId: member.id });
          }}>Исключить</button>}
        </div>}
      </li>)}
    </ul>
    {isOwner ? <>
      <p className="mt-4 text-sm">Чтобы выйти, передайте владение другому участнику или удалите группу.</p>
      <button className="ui-button ui-button-danger mt-2" disabled={busy} onClick={async () => {
        if (await confirm(`Удалить группу «${profile.group.name}»? Все участники будут исключены. Это действие нельзя отменить.`, "Удалить")) run("delete", {}, "Группа удалена.");
      }}>Удалить группу</button>
    </> : <button className="ui-button ui-button-danger mt-4" disabled={busy} onClick={async () => {
      if (await confirm(`Выйти из группы «${profile.group.name}»?`, "Выйти")) run("leave");
    }}>Выйти из группы</button>}
  </>;
}

function GroupChoices({ profile, run, busy }) {
  const [name, setName] = useState("");
  const [query, setQuery] = useState("");
  return <>
    <section className="account-block">
    <h3>Мои группы</h3>
    <label className="account-field">Активная группа
      <select value={profile.group?.id ?? ""} disabled={busy} onChange={event => run("select", {
        groupId: event.target.value ? Number(event.target.value) : null,
      }, "Активная группа изменена.")}>
        <option value="">Общее пространство</option>
        {(profile.groups || []).map(group => <option value={group.id} key={group.id}>{group.name} · {groupRoles[group.role]}</option>)}
      </select>
    </label>
    <p className="account-description">Склад и новые миссии относятся к активной группе. Для каждой группы у вас своя роль.</p>
    </section>
    <section className="account-block">
    <h3>Создать группу</h3>
    <form className="account-controls" onSubmit={event => {
      event.preventDefault();
      void run("create", { name });
    }}>
      <label>Название группы
        <input required maxLength={255} value={name} onChange={event => setName(event.target.value)} />
      </label>
      <button className="ui-button ui-button-primary" disabled={busy}>Создать группу</button>
    </form>
    </section>
    <section className="account-block">
    <h3>Найти группу</h3>
    <form className="account-controls" onSubmit={event => { event.preventDefault(); run("search", { query }); }}>
      <label>Название группы<input required minLength={2} maxLength={255} value={query} onChange={event => setQuery(event.target.value)} /></label>
      <button className="ui-button ui-button-primary" disabled={busy}>Найти</button>
    </form>
    {profile.searchResults && <div className="account-search-results">
      {profile.searchResults.length === 0 && <p className="account-description">Группы с таким названием не найдены.</p>}
      {profile.searchResults.map(group => <div key={group.id} className="account-row">
        <div><strong>{group.name}</strong><span className="account-description">Группа №{group.id}</span></div>
        <button disabled={busy || group.joined || group.requested} onClick={() => run("request", { groupId: group.id }, "Заявка отправлена. Дождитесь одобрения.")}>
          {group.joined ? "Вы участник" : group.requested ? "Заявка отправлена" : "Подать заявку"}
        </button>
      </div>)}
    </div>}
    {(profile.sentRequests || []).length > 0 && <div className="mt-4"><h4>Отправленные заявки</h4>
      {profile.sentRequests.map(request => <div key={request.id} className="account-row">
        <span>{request.group_name}</span>
        <button disabled={busy} onClick={() => run("cancel-request", { requestId: request.id }, "Заявка отменена.")}>Отменить заявку</button>
      </div>)}
    </div>}
    </section>
    <section className="account-block">
    <h3>Приглашения</h3>
    {profile.invitations.length ? <ul className="mt-2 divide-y divide-current/10">
      {profile.invitations.map(invitation => <li key={invitation.id} className="account-row">
        <div><strong>{invitation.group_name}</strong><div className="text-sm">От {invitation.inviter}</div></div>
        <div className="account-controls">
          <button className="app-nav-link" disabled={busy} onClick={() => run("accept", { invitationId: invitation.id })}>Принять</button>
          <button className="app-nav-link" disabled={busy} onClick={() => run("decline", { invitationId: invitation.id })}>Отклонить</button>
        </div>
      </li>)}
    </ul> : <p className="mt-2 text-sm">Входящих приглашений нет.</p>}
    </section>
  </>;
}

function AdminUsers({ username, canManage, onUnauthorized, confirm }) {
  const [page, setPage] = useState(null);
  const [cursors, setCursors] = useState([null]);
  const after = cursors.at(-1);
  const [busy, setBusy] = useState(true);
  const [feedback, setFeedback] = useState(null);

  useEffect(() => {
    const controller = new AbortController();
    listUsers(controller.signal, after).then(result => setPage(result), error => {
      if (controller.signal.aborted) return;
      if (error.status === 401) onUnauthorized();
      else setFeedback(errorMessage(error));
    }).finally(() => { if (!controller.signal.aborted) setBusy(false); });
    return () => controller.abort();
  }, [after, onUnauthorized]);

  function goTo(nextCursors) {
    setBusy(true);
    setFeedback(null);
    setPage(null);
    setCursors(nextCursors);
  }

  async function change(user, changes, question) {
    if (question && !await confirm(question, "Применить")) return;
    setBusy(true);
    setFeedback(null);
    try { setPage(await updateUser(user.id, changes, after)); }
    catch (error) {
      if (error.status === 401) onUnauthorized();
      else setFeedback(errorMessage(error));
    } finally { setBusy(false); }
  }

  return <section className="mt-8" aria-busy={busy}>
    <h2 className="text-lg font-semibold">Пользователи</h2>
    {feedback && <p className="my-2 text-sm" role="alert">{feedback}</p>}
    {!page && busy && <p role="status">Загрузка…</p>}
    {page && <ul className="mt-2 divide-y divide-current/10">
      {page.users.map(user => <li key={user.id} className="account-row">
        <div>
          <strong>{user.username}</strong> <span className="text-sm">{user.email}</span>
          <div className="text-sm">
            {globalRoles[user.role] || user.role}
            {user.is_active ? "" : " · заблокирован"}
            {user.email_verified ? "" : " · почта не подтверждена"}
            {user.group_name ? ` · группа «${user.group_name}»` : ""}
          </div>
        </div>
        {canManage && user.username !== username && <div className="account-controls">
          <button className="app-nav-link" disabled={busy} onClick={() => change(user, { role: user.role === "admin" ? "user" : "admin" },
            user.role === "admin" ? `Снять права администратора с ${user.username}?` : `Назначить ${user.username} администратором?`)}>
            {user.role === "admin" ? "Снять админа" : "Сделать админом"}
          </button>
          <button className="app-nav-link" disabled={busy} onClick={() => change(user, { isActive: !user.is_active },
            user.is_active ? `Заблокировать ${user.username}? Все его сессии будут завершены.` : null)}>
            {user.is_active ? "Заблокировать" : "Разблокировать"}
          </button>
        </div>}
      </li>)}
    </ul>}
    {(cursors.length > 1 || page?.nextCursor != null) && <nav className="account-controls mt-4" aria-label="Страницы пользователей">
      <button className="app-nav-link" disabled={busy || cursors.length === 1} onClick={() => goTo(cursors.slice(0, -1))}>Назад</button>
      <button className="app-nav-link" disabled={busy || page?.nextCursor == null} onClick={() => goTo([...cursors, page.nextCursor])}>Далее</button>
    </nav>}
  </section>;
}

export default function Account() {
  const navigate = useNavigate();
  const hasAccount = hasAccountSession();
  const [profile, setProfile] = useState(null);
  const [busy, setBusy] = useState(true);
  const [feedback, setFeedback] = useState(null);
  const [section, setSection] = useState("profile");
  const { confirm, dialog } = useConfirmation();
  const feedbackRef = useRef(null);
  useEffect(() => {
    if (feedback) {
      feedbackRef.current?.scrollIntoView?.({ block: "nearest", behavior: "smooth" });
      feedbackRef.current?.focus({ preventScroll: true });
    }
  }, [feedback]);
  const [onUnauthorized] = useState(() => () => {
    clearSession();
    navigate("/login", { replace: true });
  });

  useEffect(() => {
    if (!hasAccount) return;
    const controller = new AbortController();
    groupRequest(null, {}, controller.signal).then(setProfile, error => {
      if (controller.signal.aborted) return;
      if (error.status === 401) {
        onUnauthorized();
        return;
      }
      setFeedback({ error: true, text: errorMessage(error) });
    }).finally(() => {
      if (!controller.signal.aborted) setBusy(false);
    });
    return () => controller.abort();
  }, [hasAccount, onUnauthorized]);

  async function run(action, body, message) {
    setBusy(true);
    setFeedback(null);
    try {
      const result = await groupRequest(action, body);
      setProfile(previous => {
        const searchResults = result.searchResults ?? previous?.searchResults;
        return { ...result, searchResults: searchResults?.map(group => ({
          ...group, joined: (result.groups || []).some(item => item.id === group.id),
          requested: (result.sentRequests || []).some(item => item.group_id === group.id),
        })) };
      });
      if (message) setFeedback({ text: message });
      return true;
    } catch (error) {
      if (error.status === 401) onUnauthorized();
      else {
        setFeedback({ error: true, text: errorMessage(error) });
        if (error.status === 403 || error.status === 404 || error.status === 409) {
          await groupRequest().then(setProfile, () => {});
        }
      }
      return false;
    } finally {
      setBusy(false);
    }
  }

  async function signOutEverywhere() {
    if (!await confirm("Завершить все сессии, включая эту? Для продолжения потребуется войти снова.", "Завершить сессии")) return;
    setBusy(true);
    try {
      await logoutEverywhere();
      onUnauthorized();
    } catch (error) {
      if (error.status === 401) onUnauthorized();
      else setFeedback({ error: true, text: errorMessage(error) });
      setBusy(false);
    }
  }

  if (!hasAccount) return <Navigate to="/login" replace />;
  const permissions = profile?.account?.permissions || [];
  return <div className="account-page">
    <AppHeader />
    <main className="account-layout" aria-busy={busy}>
      <aside className="account-navigation">
        <h1>Аккаунт</h1>
        <nav aria-label="Разделы аккаунта">
          {[["profile", "Профиль"], ["groups", "Группы и приглашения"], ["security", "Безопасность"],
            ...(permissions.includes("users.view") ? [["users", "Пользователи"]] : [])].map(([key, label]) =>
            <button key={key} aria-current={section === key ? "page" : undefined} onClick={() => setSection(key)}>{label}</button>)}
        </nav>
      </aside>
      <div className="account-panel">
      <div className="account-row">
        <div>
          <h2 className="text-2xl font-semibold">{{profile:"Профиль",groups:"Группы и приглашения",security:"Безопасность",users:"Пользователи"}[section]}</h2>
          {profile && <p className="mt-1 text-sm">
            Вы вошли как {profile.username}
            {profile.account?.role ? ` · ${globalRoles[profile.account.role] || profile.account.role}` : ""}
          </p>}
        </div>
        <button className="app-nav-link" disabled={busy} onClick={() => run()}>Обновить</button>
      </div>
      {feedback && <p ref={feedbackRef} tabIndex={-1} className={`account-feedback ${feedback.error ? "account-feedback-error" : ""}`} role={feedback.error ? "alert" : "status"}>{feedback.text}</p>}
      {!profile && busy && <p role="status">Загрузка…</p>}
      {profile && <section hidden={section !== "profile"} className="account-block">
        <h3>Личные данные</h3>
        <dl className="account-details">
          <div><dt>Логин</dt><dd>{profile.username}</dd></div>
          <div><dt>Электронная почта</dt><dd>{profile.email || "Не указана"}</dd></div>
          <div><dt>Роль в приложении</dt><dd>{globalRoles[profile.account?.role] || "Пользователь"}</dd></div>
          <div><dt>Активная группа</dt><dd>{profile.group?.name || "Общее пространство"}</dd></div>
        </dl>
      </section>}
      {profile && <section hidden={section !== "groups"}>
        <GroupChoices profile={profile} run={run} busy={busy} />
        {profile.group && <section className="account-block"><h3>{profile.group.name}</h3>
          <GroupMembers key={profile.group.id} profile={profile} run={run} busy={busy} confirm={confirm} />
        </section>}
      </section>}
      <section hidden={section !== "security"} className="account-block">
        <h3>Вход и сессии</h3>
        <p className="account-description">Завершите все сессии, если входили с чужого устройства.</p>
        <button className="ui-button ui-button-danger" disabled={busy} onClick={signOutEverywhere}>Выйти на всех устройствах</button>
        <p className="account-description">Восстановление пароля пока недоступно.</p>
      </section>
      {permissions.includes("users.view") && <div hidden={section !== "users"}><AdminUsers username={profile.username}
        canManage={permissions.includes("users.manage")} onUnauthorized={onUnauthorized} confirm={confirm} /></div>}
      </div>
    </main>
    {dialog}
  </div>;
}
