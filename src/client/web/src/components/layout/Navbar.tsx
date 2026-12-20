import { Link, useNavigate } from 'react-router-dom';
import { useAuth } from '../../hooks/useAuth';
import { useWallet } from '../../hooks/useWallet';
import { NETWORK } from '../../lib/config';
import { shortPublicKey } from '../../lib/validation/public-key';

export function Navbar() {
  const { isAuthenticated, publicKey, logout } = useAuth();
  const { isUnlocked } = useWallet();
  const navigate = useNavigate();

  const handleLogout = async () => {
	await logout();
	navigate('/');
  };

  return (
	<header className="border-b border-catena-border bg-catena-surface">
	  <div className="mx-auto flex max-w-5xl flex-wrap items-center justify-between gap-3 px-4 py-3">
		<div className="flex items-center gap-3">
		  <Link to="/" className="text-lg font-bold tracking-tight text-catena-text">
			Catena
		  </Link>
		  <span className="rounded-full bg-catena-secondary/60 px-2.5 py-1 text-xs font-medium text-catena-text">
			{NETWORK}
		  </span>
		</div>
		{isAuthenticated && publicKey ? (
		  <div className="flex flex-wrap items-center gap-3 text-sm">
			<span className="font-mono text-xs text-catena-muted" title={publicKey}>
			  {shortPublicKey(publicKey)}
			</span>
			<span
			  className={`rounded-full px-2.5 py-1 text-xs font-medium ${
				isUnlocked
				  ? 'bg-catena-secondary/60 text-catena-success'
				  : 'bg-catena-accent/60 text-catena-warning'
			  }`}
			>
			  {isUnlocked ? 'Unlocked' : 'Locked'}
			</span>
			<Link
			  to="/app"
			  className="rounded-lg px-2.5 py-1.5 font-medium text-catena-text hover:bg-catena-border/60"
			>
			  Cabinet
			</Link>
			<Link
			  to="/app/send"
			  className="rounded-lg px-2.5 py-1.5 font-medium text-catena-text hover:bg-catena-border/60"
			>
			  Send
			</Link>
			<button
			  type="button"
			  onClick={() => void handleLogout()}
			  className="rounded-lg px-2.5 py-1.5 font-medium text-catena-error hover:bg-catena-error/10"
			>
			  Logout
			</button>
		  </div>
		) : (
		  <div className="flex items-center gap-2 text-sm">
			<Link
			  to="/login"
			  className="rounded-lg px-3 py-1.5 font-medium text-catena-text hover:bg-catena-border/60"
			>
			  Login
			</Link>
			<Link
			  to="/signup"
			  className="rounded-lg bg-catena-primary px-3 py-1.5 font-semibold text-catena-text hover:bg-catena-primary-strong"
			>
			  Create wallet
			</Link>
		  </div>
		)}
	  </div>
	</header>
  );
}
