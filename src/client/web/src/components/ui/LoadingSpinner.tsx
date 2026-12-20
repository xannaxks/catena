interface LoadingSpinnerProps {
  label?: string;
}

export function LoadingSpinner({ label = 'Loading…' }: LoadingSpinnerProps) {
  return (
	<div className="flex items-center gap-2 text-sm text-catena-muted" role="status">
	  <span className="h-4 w-4 animate-spin rounded-full border-2 border-catena-border border-t-catena-primary-strong" />
	  <span>{label}</span>
	</div>
  );
}
