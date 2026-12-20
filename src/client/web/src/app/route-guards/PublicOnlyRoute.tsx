import { Navigate, Outlet } from 'react-router-dom';
import { LoadingSpinner } from '../../components/ui/LoadingSpinner';
import { useAuth } from '../../hooks/useAuth';

export function PublicOnlyRoute() {
  const { status } = useAuth();

  if (status === 'initializing') {
	return (
	  <div className="flex min-h-screen items-center justify-center">
		<LoadingSpinner label="Checking session…" />
	  </div>
	);
  }

  if (status === 'authenticated') {
	return <Navigate to="/app" replace />;
  }

  return <Outlet />;
}
