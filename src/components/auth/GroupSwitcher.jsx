import { useEffect, useState } from "react";
import { groupRequest } from "../../lib/auth/groupApi";
import { hasAccountSession } from "../../lib/auth/authSession";

export default function GroupSwitcher({ onProfile }) {
  const [profile, setProfile] = useState(null);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const authenticated = hasAccountSession();
  useEffect(() => {
    if (!authenticated) return;
    const controller = new AbortController();
    groupRequest(null, {}, controller.signal).then(setProfile, () => {});
    return () => controller.abort();
  }, [authenticated]);
  useEffect(() => { if (profile) onProfile?.(profile); }, [profile, onProfile]);
  if (!profile) return null;
  return <div className="workspace-picker">
    <label>
      <span className="sr-only">Активная группа</span>
      <select aria-label="Активная группа" value={profile.group?.id ?? ""} disabled={busy}
        onChange={async event => {
          setBusy(true);
          setError("");
          try {
            await groupRequest("select", { groupId: event.target.value ? Number(event.target.value) : null });
            window.location.reload();
          } catch { setError("Не удалось переключить группу. Повторите попытку."); setBusy(false); }
        }}>
        <option value="">Общее пространство</option>
        {(profile.groups || []).map(group => <option key={group.id} value={group.id}>{group.name}</option>)}
      </select>
    </label>
    {error && <span role="alert">{error}</span>}
  </div>;
}
