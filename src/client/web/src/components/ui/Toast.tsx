import type { ReactNode } from 'react';
import { createContext, useCallback, useContext, useMemo, useState } from 'react';

type ToastTone = 'info' | 'success' | 'error';

interface ToastItem {
  id: number;
  message: string;
  tone: ToastTone;
}

interface ToastContextValue {
  showToast: (message: string, tone?: ToastTone) => void;
}

const ToastContext = createContext<ToastContextValue | null>(null);

let nextToastId = 1;

const toneClasses: Record<ToastTone, string> = {
  info: 'border-catena-primary bg-catena-surface text-catena-text',
  success: 'border-catena-secondary bg-catena-secondary/40 text-catena-text',
  error: 'border-catena-error bg-catena-surface text-catena-error',
};

export function ToastProvider({ children }: { children: ReactNode }) {
  const [toasts, setToasts] = useState<ToastItem[]>([]);

  const showToast = useCallback((message: string, tone: ToastTone = 'info') => {
	const id = nextToastId++;
	setToasts((current) => [...current, { id, message, tone }]);
	window.setTimeout(() => {
	  setToasts((current) => current.filter((toast) => toast.id !== id));
	}, 4500);
  }, []);

  const value = useMemo(() => ({ showToast }), [showToast]);

  return (
	<ToastContext.Provider value={value}>
	  {children}
	  <div
		className="pointer-events-none fixed bottom-4 right-4 z-50 flex max-w-sm flex-col gap-2"
		aria-live="polite"
	  >
		{toasts.map((toast) => (
		  <div
			key={toast.id}
			className={`pointer-events-auto rounded-xl border px-4 py-3 text-sm shadow-md ${toneClasses[toast.tone]}`}
		  >
			{toast.message}
		  </div>
		))}
	  </div>
	</ToastContext.Provider>
  );
}

export function useToast(): ToastContextValue {
  const context = useContext(ToastContext);
  if (!context) {
	throw new Error('useToast must be used within ToastProvider');
  }
  return context;
}
