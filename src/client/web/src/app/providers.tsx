import type { ReactNode } from 'react';
import { ToastProvider } from '../components/ui/Toast';
import { AccountProvider } from '../store/account.store';
import { AuthProvider } from '../store/auth.store';
import { WalletProvider } from '../store/wallet.store';

export function AppProviders({ children }: { children: ReactNode }) {
  return (
	<ToastProvider>
	  <WalletProvider>
		<AuthProvider>
		  <AccountProvider>{children}</AccountProvider>
		</AuthProvider>
	  </WalletProvider>
	</ToastProvider>
  );
}
