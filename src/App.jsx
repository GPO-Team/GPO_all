import { lazy, Suspense } from "react";
import { Navigate, Route, Routes } from "react-router-dom";
import RequireAuth from "./components/auth/RequireAuth";
import PageLoading from "./components/PageLoading";

const Dashboard = lazy(() => import("./pages/Dashboard"));
const Warehouse = lazy(() => import("./pages/Warehouse"));
const Login = lazy(() => import("./pages/Login"));
const Account = lazy(() => import("./pages/Account"));

export default function App() {
  return (
    <Routes>
      <Route path="/" element={<Navigate to="/dashboard" replace />} />
      <Route path="/login" element={<Suspense fallback={<PageLoading />}><Login /></Suspense>} />
      <Route path="/account" element={<RequireAuth required><Suspense fallback={<PageLoading />}><Account /></Suspense></RequireAuth>} />
      <Route path="/warehouse" element={<RequireAuth><Suspense fallback={<PageLoading label="Загружаем склад…" />}><Warehouse /></Suspense></RequireAuth>} />
      <Route
        path="/dashboard"
        element={
          <RequireAuth><Suspense fallback={<PageLoading label="Загружаем планировщик…" />}>
            <Dashboard />
          </Suspense></RequireAuth>
        }
      />
      <Route path="*" element={<Navigate to="/" replace />} />
    </Routes>
  );
}
