// This configuration selects `sdk/js/tests` for the shared Playwright projects.
// Playwright owns the configuration and creates it on the Node.js thread
// that loads this module.
import { defineConfig } from '@playwright/test';
import { browserConfig } from '../../tests/support/browser/playwright.js';

export default defineConfig(browserConfig, { testDir: 'tests' });
