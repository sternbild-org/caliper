import { defineConfig } from '@playwright/test';
import { browserConfig } from '../../tests/support/browser/playwright.js';

export default defineConfig(browserConfig, { testDir: 'tests' });
