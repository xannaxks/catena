import type { ButtonHTMLAttributes } from 'react';

type Variant = 'primary' | 'secondary' | 'ghost' | 'danger';

interface ButtonProps extends ButtonHTMLAttributes<HTMLButtonElement> {
  variant?: Variant;
}

const variantClasses: Record<Variant, string> = {
  primary:
	'bg-catena-primary text-catena-text hover:bg-catena-primary-strong focus-visible:ring-catena-primary-strong',
  secondary:
	'bg-catena-secondary text-catena-text hover:brightness-95 focus-visible:ring-catena-success',
  ghost:
	'bg-transparent text-catena-text hover:bg-catena-border/60 focus-visible:ring-catena-primary-strong',
  danger:
	'bg-catena-error text-white hover:brightness-95 focus-visible:ring-catena-error',
};

export function Button({
  variant = 'primary',
  className = '',
  type = 'button',
  ...props
}: ButtonProps) {
  return (
	<button
	  type={type}
	  className={`inline-flex items-center justify-center gap-2 rounded-xl px-4 py-2.5 text-sm font-semibold transition-colors duration-150 focus-visible:outline-none focus-visible:ring-2 focus-visible:ring-offset-2 disabled:cursor-not-allowed disabled:opacity-50 ${variantClasses[variant]} ${className}`}
	  {...props}
	/>
  );
}
