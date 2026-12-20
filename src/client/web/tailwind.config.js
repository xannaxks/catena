/** @type {import('tailwindcss').Config} */
export default {
  content: ['./index.html', './src/**/*.{ts,tsx}'],
  theme: {
	extend: {
	  colors: {
		catena: {
		  bg: '#f7f8fc',
		  surface: '#ffffff',
		  primary: '#a9b8e8',
		  'primary-strong': '#8799d8',
		  secondary: '#b9dccf',
		  accent: '#e8c7d8',
		  text: '#273047',
		  muted: '#5f6880',
		  border: '#e6e9f1',
		  error: '#b84f5c',
		  success: '#3d7a62',
		  warning: '#8a6a2f',
		},
	  },
	},
  },
  plugins: [],
};
