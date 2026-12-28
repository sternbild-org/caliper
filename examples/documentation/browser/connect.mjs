import { connect } from 'http://127.0.0.1:7340/caliper-view.js';

const client = connect('ws://127.0.0.1:7340/v3/stream?token=TOKEN');
client.listen({
  onViews(views) {
    console.log('views:', views.map((v) => v.name));
  },
  onStatus(state) {
    console.log('status:', state);
  },
});
client.connect();

const plate = document.createElement('caliper-view');
plate.setAttribute('view', 'weights');
plate.source = client;
document.body.append(plate);
