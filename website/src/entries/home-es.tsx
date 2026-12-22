import { es } from '../i18n/es';
import { HomePage } from '../pages/Home';
import '../styles/base.css';
import '../styles/home.css';
import { mount } from './mount';

mount(<HomePage />, 'es', es);
