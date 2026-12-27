import type { APIRoute } from 'astro';
import { locales } from '../i18n';

export const GET: APIRoute = ({ site }) => {
  const abs = (p: string) => new URL(p, site).href;
  const alts = [...locales.map((l) => [l.code, l.path]), ['x-default', '/en.html']]
    .map(([code, path]) => `    <xhtml:link rel="alternate" hreflang="${code}" href="${abs(path)}"/>`).join('\n');
  const pages = locales.map((l) => `  <url>\n    <loc>${abs(l.path)}</loc>\n${alts}\n  </url>`);
  const docs = ['/support.html', '/privacy.html', '/terms.html'].map((p) => `  <url><loc>${abs(p)}</loc></url>`);
  return new Response(
    `<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">\n${[...pages, ...docs].join('\n')}\n</urlset>\n`,
    { headers: { 'Content-Type': 'application/xml' } },
  );
};
