const buttonBase =
  "ui-button";
export const buttonClass = `${buttonBase} ui-button-secondary`;
export const primaryClass = `${buttonBase} ui-button-primary`;

export function Button({ primary, className = "", ...props }) {
  return (
    <button
      type="button"
      className={`${primary ? primaryClass : buttonClass} ${className}`}
      {...props}
    />
  );
}

export function Field({ label, value, onChange, type = "number", ...props }) {
  return (
    <label className="block min-w-0 text-xs font-medium text-stone-600">
      <span>{label}</span>
      <input
        aria-label={label}
        type={type}
        value={value}
        onChange={(event) => onChange(event.target.value)}
        className="ui-input mt-1.5 w-full min-w-0"
        step={type === "number" ? "any" : undefined}
        {...props}
      />
    </label>
  );
}

export function Panel({ title, eyebrow, children, action, className = "" }) {
  return (
    <section
      className={`min-w-0 rounded-2xl border border-stone-200 bg-white p-5 shadow-sm sm:p-6 ${className}`}
    >
      <div className="mb-5 flex flex-wrap items-start justify-between gap-3">
        <div>
          {eyebrow && (
            <p className="mb-1 text-[10px] font-bold uppercase tracking-[0.18em] text-stone-400">
              {eyebrow}
            </p>
          )}
          <h2 className="text-lg font-semibold tracking-tight text-slate-900">{title}</h2>
        </div>
        {action}
      </div>
      {children}
    </section>
  );
}
