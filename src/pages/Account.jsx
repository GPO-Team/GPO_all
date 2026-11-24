import { useEffect, useState } from "react";
import { Link, Navigate, useNavigate } from "react-router-dom";
import ThemeToggle from "../components/ThemeToggle";
import { groupRequest, logout } from "../lib/auth/groupApi";
import { clearSession, hasAccountSession } from "../lib/auth/authSession";

const roles = { owner: "Владелец", manager: "Руководитель", member: "Участник" };
const errors = {
  already_in_group: "Вы уже состоите в группе.",
  invalid_group_name: "Введите название группы длиной до 255 символов.",
  invalid_username: "Проверьте логин пользователя.",
  user_not_found: "Пользователь с таким логином не найден.",
  invitee_in_group: "Этот пользователь уже состоит в группе.",
  invitation_not_found: "Приглашение больше недоступно.",
  owner_required: "Действие доступно только владельцу группы.",
  group_not_found: "Вы больше не состоите в этой группе.",
  member_not_found: "Пользователь больше не состоит в вашей группе.",
  inactive_member: "Этот пользователь сейчас неактивен.",
  transfer_required: "Перед выходом передайте владение группой.",
};
const errorMessage = error => Object.hasOwn(errors, error.code)
  ? errors[error.code] : "Не удалось выполнить запрос. Попробуйте ещё раз.";

function GroupMembers({ profile, run, busy }) {
  const [username, setUsername] = useState("");
  const current = profile.members.find(member => member.username === profile.username);
  const isOwner = current?.role === "owner";

  return <>
    {isOwner && <form className="account-controls" onSubmit={async event => {
      event.preventDefault();
      if (await run("invite", { username }, "Приглашение отправлено.")) setUsername("");
    }}>
      <label>Пригласить по логину
        <input required maxLength={64} value={username} onChange={event => setUsername(event.target.value)} />
      </label>
      <button className="app-nav-link" disabled={busy}>Пригласить</button>
    </form>}
    <h2 className="mt-6 text-lg font-semibold">Участники</h2>
    <ul className="mt-2 divide-y divide-current/10">
      {profile.members.map(member => <li key={member.id} className="account-row">
        <div><strong>{member.username}</strong><div className="text-sm">{roles[member.role]}</div></div>
        {isOwner && member.role !== "owner" && <div className="account-controls">
          <button className="app-nav-link" disabled={busy} onClick={() => run("role", {
            userId: member.id, role: member.role === "member" ? "manager" : "member",
          })}>{member.role === "member" ? "Повысить" : "Понизить"}</button>
          <button className="app-nav-link" disabled={busy} onClick={() => {
            if (window.confirm(`Передать группу пользователю ${member.username}?`)) run("transfer", { userId: member.id });
          }}>Передать владение</button>
          <button className="app-nav-link" disabled={busy} onClick={() => {
            if (window.confirm(`Исключить ${member.username} из группы?`)) run("remove", { userId: member.id });
          }}>Исключить</button>
        </div>}
      </li>)}
    </ul>
    {isOwner ? <p className="mt-4 text-sm">Чтобы выйти, сначала передайте владение другому участнику.</p>
      : <button className="app-nav-link mt-4" disabled={busy} onClick={() => {
        if (window.confirm(`Выйти из группы «${profile.group.name}»?`)) run("leave");
      }}>Выйти из группы</button>}
  </>;
}

function GroupChoices({ invitations, run, busy }) {
  const [name, setName] = useState("");
  return <>
    <form className="account-controls" onSubmit={event => {
      event.preventDefault();
      void run("create", { name });
    }}>
      <label>Название группы
        <input required maxLength={255} value={name} onChange={event => setName(event.target.value)} />
      </label>
      <button className="app-nav-link" disabled={busy}>Создать группу</button>
    </form>
    <h2 className="mt-6 text-lg font-semibold">Приглашения</h2>
    {invitations.length ? <ul className="mt-2 divide-y divide-current/10">
      {invitations.map(invitation => <li key={invitation.id} className="account-row">
        <div><strong>{invitation.group_name}</strong><div className="text-sm">От {invitation.inviter}</div></div>
        <div className="account-controls">
          <button className="app-nav-link" disabled={busy} onClick={() => run("accept", { invitationId: invitation.id })}>Принять</button>
          <button className="app-nav-link" disabled={busy} onClick={() => run("decline", { invitationId: invitation.id })}>Отклонить</button>
        </div>
      </li>)}
    </ul> : <p className="mt-2 text-sm">Входящих приглашений нет.</p>}
  </>;
}

export default function Account() {
  const navigate = useNavigate();
  const hasAccount = hasAccountSession();
  const [profile, setProfile] = useState(null);
  const [busy, setBusy] = useState(true);
  const [feedback, setFeedback] = useState(null);

  useEffect(() => {
    if (!hasAccount) return;
    const controller = new AbortController();
    groupRequest(null, {}, controller.signal).then(setProfile, error => {
      if (controller.signal.aborted) return;
      if (error.status === 401) {
        clearSession();
        navigate("/login", { replace: true });
        return;
      }
      setFeedback({ error: true, text: errorMessage(error) });
    }).finally(() => {
      if (!controller.signal.aborted) setBusy(false);
    });
    return () => controller.abort();
  }, [hasAccount, navigate]);

  async function run(action, body, message) {
    setBusy(true);
    setFeedback(null);
    try {
      setProfile(await groupRequest(action, body));
      if (message) setFeedback({ text: message });
      return true;
    } catch (error) {
      if (error.status === 401) {
        clearSession();
        navigate("/login", { replace: true });
      } else {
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

  if (!hasAccount) return <Navigate to="/login" replace />;
  return <div className="account-page">
    <header className="app-header flex-wrap">
      <span className="app-brand">GPO</span>
      <Link className="app-nav-link" to="/dashboard">Планировщик</Link>
      <Link className="app-nav-link" to="/warehouse">Склад</Link>
      <div className="app-header-spacer" />
      <ThemeToggle />
      <Link className="app-nav-link" to="/login" onClick={logout}>Выйти</Link>
    </header>
    <main className="account-panel mx-auto mt-6 max-w-3xl rounded-xl border p-5 sm:p-8" aria-busy={busy}>
      <div className="account-row">
        <div>
          <h1 className="text-2xl font-semibold">{profile?.group?.name || "Личный кабинет"}</h1>
          {profile && <p className="mt-1 text-sm">Вы вошли как {profile.username}</p>}
        </div>
        <button className="app-nav-link" disabled={busy} onClick={() => run()}>Обновить</button>
      </div>
      {feedback && <p className="my-3 text-sm" role={feedback.error ? "alert" : "status"}>{feedback.text}</p>}
      {!profile && busy && <p role="status">Загрузка…</p>}
      {profile?.group && <GroupMembers profile={profile} run={run} busy={busy} />}
      {profile && !profile.group && <GroupChoices invitations={profile.invitations} run={run} busy={busy} />}
    </main>
  </div>;
}
