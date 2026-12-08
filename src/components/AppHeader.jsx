import { Link, useLocation } from "react-router-dom";
import ThemeToggle from "./ThemeToggle";
import GroupSwitcher from "./auth/GroupSwitcher";
import { logout } from "../lib/auth/groupApi";
import { hasAccountSession } from "../lib/auth/authSession";

export default function AppHeader({ onWorkspaceProfile }) {
  const { pathname } = useLocation();
  const authenticated = hasAccountSession();
  return <header className="app-header">
    <nav className="app-navigation" aria-label="Основная навигация">
      {[["/dashboard", "Планировщик"], ["/warehouse", "Склад и размещение"],
        ...(authenticated ? [["/account", "Аккаунт"]] : [])].map(([to, label]) =>
        <Link key={to} to={to} className="app-nav-link" aria-current={pathname === to ? "page" : undefined}>{label}</Link>)}
    </nav>
    <div className="app-header-actions">
      {authenticated && pathname !== "/account" && <GroupSwitcher onProfile={onWorkspaceProfile} />}
      <ThemeToggle />
      <Link to="/login" className="app-nav-link" onClick={logout}>Выйти</Link>
    </div>
  </header>;
}
