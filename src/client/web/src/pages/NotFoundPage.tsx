import { Link } from 'react-router-dom';
import { Card } from '../components/ui/Card';

export function NotFoundPage() {
  return (
	<div className="flex min-h-screen items-center justify-center bg-catena-bg p-4">
	  <Card className="max-w-md space-y-3 text-center">
		<h1 className="text-2xl font-bold text-catena-text">Page not found</h1>
		<p className="text-sm text-catena-muted">The page you requested does not exist.</p>
		<Link
		  to="/"
		  className="inline-block rounded-xl bg-catena-primary px-4 py-2 text-sm font-semibold text-catena-text hover:bg-catena-primary-strong"
		>
		  Go to landing page
		</Link>
	  </Card>
	</div>
  );
}
