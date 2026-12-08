export default function PageLoading({ label = "Загружаем страницу…" }) {
  return <div className="page-loading" role="status" aria-live="polite">
    <span className="loading-indicator" aria-hidden="true" />
    <span>{label}</span>
  </div>;
}
