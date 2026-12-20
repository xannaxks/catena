import type { ReactNode } from 'react';
import { useEffect } from 'react';

interface ModalProps {
  open: boolean;
  title: string;
  onClose: () => void;
  children: ReactNode;
}

export function Modal({ open, title, onClose, children }: ModalProps) {
  useEffect(() => {
	if (!open) {
	  return;
	}
	const onKeyDown = (event: KeyboardEvent) => {
	  if (event.key === 'Escape') {
		onClose();
	  }
	};
	window.addEventListener('keydown', onKeyDown);
	return () => window.removeEventListener('keydown', onKeyDown);
  }, [open, onClose]);

  if (!open) {
	return null;
  }
  return (
	<div
	  className="fixed inset-0 z-50 flex items-center justify-center bg-catena-text/30 p-4"
	  role="presentation"
	  onMouseDown={(event) => {
		if (event.target === event.currentTarget) {
		  onClose();
		}
	  }}
	>
	  <div
		role="dialog"
		aria-modal="true"
		aria-label={title}
		className="w-full max-w-lg rounded-2xl border border-catena-border bg-catena-surface p-5 shadow-lg"
	  >
		<div className="mb-4 flex items-center justify-between gap-4">
		  <h2 className="text-lg font-semibold text-catena-text">{title}</h2>
		  <button
			type="button"
			onClick={onClose}
			aria-label="Close dialog"
			className="rounded-lg px-2 py-1 text-catena-muted hover:bg-catena-border/60 hover:text-catena-text"
		  >
			✕
		  </button>
		</div>
		{children}
	  </div>
	</div>
  );
}
