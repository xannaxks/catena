import { useState } from 'react';
import { mnemonicWords } from '../../wallet/mnemonic';

interface MnemonicInputProps {
  id: string;
  label?: string;
  value: string;
  onChange: (value: string) => void;
  error?: string;
  disabled?: boolean;
}

export function MnemonicInput({
  id,
  label = 'Recovery phrase',
  value,
  onChange,
  error,
  disabled,
}: MnemonicInputProps) {
  const [visible, setVisible] = useState(false);
  const count = mnemonicWords(value).length;

  return (
	<div className="space-y-1.5">
	  <div className="flex items-center justify-between">
		<label htmlFor={id} className="text-sm font-medium text-catena-text">
		  {label}
		</label>
		<button
		  type="button"
		  onClick={() => setVisible((current) => !current)}
		  className="text-xs font-medium text-catena-muted underline-offset-2 hover:underline"
		  aria-pressed={visible}
		>
		  {visible ? 'Hide words' : 'Show words'}
		</button>
	  </div>
	  <textarea
		id={id}
		value={value}
		onChange={(event) => onChange(event.target.value)}
		disabled={disabled}
		rows={3}
		spellCheck={false}
		autoComplete="off"
		autoCapitalize="none"
		aria-invalid={error ? true : undefined}
		aria-describedby={error ? `${id}-error` : `${id}-hint`}
		placeholder="Enter all 24 words separated by spaces"
		className={`w-full resize-y rounded-xl border bg-catena-surface px-3.5 py-2.5 font-mono text-sm text-catena-text placeholder:font-sans placeholder:text-catena-muted/70 focus:outline-none focus:ring-2 focus:ring-catena-primary-strong ${
		  error ? 'border-catena-error' : 'border-catena-border'
		} ${visible ? '' : '[-webkit-text-security:disc] [text-security:disc]'}`}
	  />
	  <div className="flex items-center justify-between text-xs text-catena-muted">
		<span id={`${id}-hint`}>Words: {count}/24</span>
	  </div>
	  {error ? (
		<p id={`${id}-error`} role="alert" className="text-sm text-catena-error">
		  {error}
		</p>
	  ) : null}
	</div>
  );
}
