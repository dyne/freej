import { readFileSync } from 'node:fs'
import { defineConfig } from 'vitepress'

let liveAssets = {}
try {
  const metadata = JSON.parse(readFileSync(new URL('../public/freej-live/deployment.json', import.meta.url), 'utf8'))
  if (metadata.version !== 1 || !metadata.assets) throw new Error('Invalid FreeJ live deployment manifest.')
  liveAssets = metadata.assets
} catch (error) {
  if (error.code !== 'ENOENT') throw error
}

const guide = [
  { text: 'Install the mixer', link: '/guide/start' },
  { text: 'FreeJ edit tutorial', link: '/guide/edit' },
  { text: 'Mix a live show', link: '/guide/live' },
  { text: 'Run a browser scene', link: '/guide/browser' },
  { text: 'Embed the Windows DLL', link: '/guide/windows' },
  { text: 'Moving to v2', link: '/guide/migration' },
  { text: 'History and credits', link: '/guide/history' }
]

export default defineConfig({
  title: 'FreeJ video mixer',
  description: 'A live video editor and compositor from Dyne.org, with tools for post-production mixing and titling.',
  base: process.env.BASE_PATH || '/',
  srcExclude: ['README.md', 'vendor/**', 'live/**'],
  vite: { define: { FREEJ_LIVE_ASSETS: JSON.stringify(liveAssets) }, ssr: { noExternal: ['@dyne/vite-theme'] } },
  themeConfig: {
    logo: '/dyne-mark.svg',
    nav: [
      { text: 'Guide', link: '/guide/start', activeMatch: '/guide/(start|live|browser|windows|edit|migration)' },
      { text: 'History', link: '/guide/history' }
    ],
    sidebar: { '/guide/': [{ text: 'FreeJ video mixer', items: guide }] },
    search: { provider: 'local' },
    socialLinks: [{ icon: 'github', link: 'https://github.com/dyne/FreeJ' }]
  }
})
