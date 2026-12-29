// Registers the shared browser tests for interpretation pieces.
import { test, expect } from '@playwright/test';
import { registerInterpPieceTests } from '../../tests/interface/interp_pieces/browser.js';
registerInterpPieceTests(test, expect);
