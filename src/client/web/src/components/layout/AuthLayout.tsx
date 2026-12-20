import { Link, Outlet } from 'react-router-dom';

export function AuthLayout() {
  return (
	<div className="min-h-screen bg-catena-bg">
	  <header className="border-b border-catena-border bg-catena-surface">
		<div className="mx-auto flex max-w-5xl items-center px-4 py-3">
		  <Link to="/" className="text-lg font-bold tracking-tight text-catena-text">
			Catena
		  </Link>
		</div>
	  </header>
	  <main className="mx-auto max-w-2xl px-4 py-10">
		<Outlet />
	  </main>
	</div>
  );
}
