function stripTrailingSlash(value: string): string {
  return value.replace(/\/+$/, '');
}

export function getConfiguredEndpoints(): string[] {
  const baseUrl = import.meta.env.VITE_API_BASE_URL?.trim();
  if (baseUrl) {
	return [stripTrailingSlash(baseUrl)];
  }
  const servers = import.meta.env.VITE_API_SERVERS?.split(',')
	.map((entry) => entry.trim())
	.filter((entry) => entry.length > 0)
	.map(stripTrailingSlash);
  if (servers && servers.length > 0) {
	return servers;
  }
  return [''];
}

let selectedBaseUrl: string | null = null;

export function getSelectedBaseUrl(): string {
  const endpoints = getConfiguredEndpoints();
  if (selectedBaseUrl !== null && endpoints.includes(selectedBaseUrl)) {
	return selectedBaseUrl;
  }
  selectedBaseUrl = endpoints[0];
  return selectedBaseUrl;
}

export function selectBaseUrl(baseUrl: string): void {
  if (getConfiguredEndpoints().includes(baseUrl)) {
	selectedBaseUrl = baseUrl;
  }
}

export function candidateBaseUrls(): string[] {
  const endpoints = getConfiguredEndpoints();
  const preferred = getSelectedBaseUrl();
  return [preferred, ...endpoints.filter((endpoint) => endpoint !== preferred)];
}

export function resetBackendSelectionForTests(): void {
  selectedBaseUrl = null;
}
