import { useCallback, useEffect, useRef, useState } from "react";

export default function useConfirmation() {
  const [request, setRequest] = useState(null);
  const resolver = useRef(null);
  const dialogRef = useRef(null);
  const cancelRef = useRef(null);
  const finish = useCallback(accepted => {
    resolver.current?.(accepted);
    resolver.current = null;
    setRequest(null);
  }, []);
  const confirm = useCallback((message, acceptLabel = "Подтвердить") => new Promise(resolve => {
    resolver.current?.(false);
    resolver.current = resolve;
    setRequest({ message, acceptLabel });
  }), []);
  useEffect(() => () => { resolver.current?.(false); }, []);
  useEffect(() => {
    if (!request) return;
    const previousFocus = document.activeElement;
    const dialog = dialogRef.current;
    if (dialog.showModal) dialog.showModal();
    else dialog.setAttribute("open", "");
    cancelRef.current?.focus();
    return () => {
      dialog.close?.();
      if (previousFocus?.isConnected) previousFocus.focus();
    };
  }, [request]);
  const dialog = request && <dialog ref={dialogRef} className="confirmation-dialog" aria-labelledby="confirmation-title"
    aria-describedby="confirmation-message" onCancel={event => { event.preventDefault(); finish(false); }}
    onClick={event => { if (event.target === event.currentTarget) finish(false); }}>
    <div className="confirmation-content">
      <h2 id="confirmation-title">Подтвердите действие</h2>
      <p id="confirmation-message">{request.message}</p>
      <div className="confirmation-actions">
        <button ref={cancelRef} className="ui-button ui-button-secondary" onClick={() => finish(false)}>Отмена</button>
        <button className="ui-button ui-button-danger" onClick={() => finish(true)}>{request.acceptLabel}</button>
      </div>
    </div>
  </dialog>;
  return { confirm, dialog };
}
