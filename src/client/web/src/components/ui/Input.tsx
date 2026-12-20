import type { ComponentPropsWithRef } from 'react';

interface InputProps extends ComponentPropsWithRef<'input'> {
  id: string;
  label: string;
  error?: string;
  hint?: string;
}

export function Input({ id, label, error, hint, className = '', ...props }: InputProps) {
  return (
	<div className="space-y-1.5">
	  <label htmlFor={id} className="block text-sm font-medium text-catena-text">
		{label}
	  </label>
	  <input
		id={id}
		aria-invalid={error ? true : undefined}
		aria-describedby={error ? `${id}-error` : hint ? `${id}-hint` : undefined}
		className={`w-full rounded-xl border bg-catena-surface px-3.5 py-2.5 text-sm text-catena-text placeholder:text-catena-muted/70 focus:outline-none focus:ring-2 focus:ring-catena-primary-strong ${
		  error ? 'border-catena-error' : 'border-catena-border'
		} ${className}`}
		{...props}
	  />
	  {error ? (
		<p id={`${id}-error`} role="alert" className="text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}
	  {!error && hint ? (
		<p id={`${id}-hint`} className="text-xs text-catena-muted">
		  {hint}
		</p>
	  ) : null}
	</div>
  );
}
