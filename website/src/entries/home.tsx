import { en } from '../i18n/en';
import { HomePage } from '../pages/Home';
import '../styles/base.css';
import '../styles/home.css';
import { mount } from './mount';

mount(<HomePage />, 'en', en);
