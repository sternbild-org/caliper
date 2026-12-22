// Keep the resolution and integrity data for npm ci. The repository
// does not publish the personal links from package metadata.
import { readFileSync, writeFileSync } from 'node:fs';

const lock = new URL('./package-lock.json', import.meta.url);
const data = JSON.parse(readFileSync(lock, 'utf8'));
for (const entry of Object.values(data.packages)) {
  delete entry.funding;
  delete entry.license;
}
writeFileSync(lock, JSON.stringify(data, null, 2) + '\n');
