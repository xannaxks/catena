import { createBrowserRouter, RouterProvider } from 'react-router-dom';
import { AppLayout } from '../components/layout/AppLayout';
import { AuthLayout } from '../components/layout/AuthLayout';
import { CabinetPage } from '../pages/CabinetPage';
import { LandingPage } from '../pages/LandingPage';
import { LoginPage } from '../pages/LoginPage';
import { NotFoundPage } from '../pages/NotFoundPage';
import { SendTokensPage } from '../pages/SendTokensPage';
import { SignupPage } from '../pages/SignupPage';
import { TransactionDetailsPage } from '../pages/TransactionDetailsPage';
import { ProtectedRoute } from './route-guards/ProtectedRoute';
import { PublicOnlyRoute } from './route-guards/PublicOnlyRoute';

const router = createBrowserRouter([
  {
	path: '/',
	element: <LandingPage />,
  },
  {
	element: <PublicOnlyRoute />,
	children: [
	  {
		element: <AuthLayout />,
		children: [
		  { path: '/signup', element: <SignupPage /> },
		  { path: '/login', element: <LoginPage /> },
		],
	  },
	],
  },
  {
	element: <ProtectedRoute />,
	children: [
	  {
		element: <AppLayout />,
		children: [
		  { path: '/app', element: <CabinetPage /> },
		  { path: '/app/send', element: <SendTokensPage /> },
		  { path: '/app/transactions/:id', element: <TransactionDetailsPage /> },
		],
	  },
	],
  },
  {
	path: '*',
	element: <NotFoundPage />,
  },
]);

export function AppRouter() {
  return <RouterProvider router={router} />;
}
