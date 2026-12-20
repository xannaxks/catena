import { Navigate, Outlet, useLocation } from 'react-router-dom';
import { LoadingSpinner } from '../../components/ui/LoadingSpinner';
import { useAuth } from '../../hooks/useAuth';

export function ProtectedRoute() {
  const { status } = useAuth();
  const location = useLocation();

  if (status === 'initializing') {
	return (
	  <div className="flex min-h-screen items-center justify-center">
		<LoadingSpinner label="Checking session…" />
	  </div>
	);
  }

  if (status !== 'authenticated') {
	return (
	  <Navigate
		to="/login"
		replace
		state={{
		  reason: status === 'expired' ? 'expired' : undefined,
		  from: location.pathname,
		}}
	  />
	);
  }

  return <Outlet />;
}
